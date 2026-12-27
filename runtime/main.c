/* SDL2 front end, files, input, pacing and test options. */
#include <stdlib.h>
#include <string.h>
#define SDL_MAIN_HANDLED
#include <SDL.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include "snes.h"
#include "runtime.h"
#include "settings.h"
#include "wide.h"

#define TITLE "Kirby Super Star"
#define NAME "super-star"

uint16_t pad_state[2];
long frame_no;
int boundary_pending;

/* options */
static int opt_wide, opt_headless, opt_fast, opt_scale, opt_window_w, opt_window_h;
static long opt_frames = -1, opt_shot_frame = -1, opt_shots_from, opt_save_at = -1;
static int opt_shot_every;
static const char *opt_shot_file, *opt_shot_dir, *opt_replay, *opt_sram, *opt_save_file, *opt_load_file, *opt_dump_file, *opt_window_shot, *opt_coverage, *opt_misses, *opt_aspect;
static FILE *record_f, *ramlog_f, *wav_f, *pace_log, *compare_f, *watch_f;
static uint32_t watched[16];
static int nwatched;
static int compare_every;
static long trace_from, trace_to;
static const char *trace_file;
static uint32_t wav_samples;

#define MAX_POKES 4096
static struct { uint32_t addr; uint8_t val; long from, to; } pokes[MAX_POKES];
static int npokes;

static SDL_Window *win;
static SDL_Renderer *ren;
static SDL_Texture *tex;
static SDL_AudioDeviceID audio_dev;
static SDL_GameController *pads[2];
static char data_dir[1024];             /* where saves and settings live: next to the exe, or app data */
static char quick_save_path[1100] = NAME ".state";
static int save_req, load_req;

/* ---- input ---- */
/* entry i of the log is what frame i+1 ends with; the second player is in the upper half */
static uint32_t *input_log;
static long input_len, input_cap;
static uint32_t record_last;
static long record_run;
static const char btn_chars[] = "BYsSUDLRAXlr";

static void input_add(uint32_t b, long n) {
    while (input_len + n > input_cap) {
        input_cap = input_cap ? input_cap * 2 : 4096;
        input_log = realloc(input_log, input_cap * sizeof *input_log);
    }
    while (n--) input_log[input_len++] = b;
}

static uint32_t parse_buttons(const char *s) {
    uint32_t b = 0;
    int player = 0;
    for (; *s; s++) {
        const char *at = strchr(btn_chars, *s);
        if (*s == '/') player = 16;
        else if (at) b |= 1u << (at - btn_chars + player);
    }
    return b;
}
static void format_buttons(uint32_t b, char *out) {
    for (int player = 0; player < 2; player++, b >>= 16) {
        if (player) { if (!b) break; *out++ = '/'; }
        else if (!(b & 0xFFFF)) *out++ = '.';
        for (int i = 0; i < BUTTONS; i++) if (b >> i & 1) *out++ = btn_chars[i];
    }
    *out = 0;
}

static void record_flush(void) {
    char buf[40];
    if (!record_f || !record_run) return;
    format_buttons(record_last, buf);
    fprintf(record_f, "%ld %s\n", record_run, buf);
    record_run = 0;
}

static uint16_t live_input(int player) {
    uint16_t b = 0;
    const Uint8 *k = SDL_GetKeyboardState(NULL);
    int alt = k[SDL_SCANCODE_LALT] || k[SDL_SCANCODE_RALT];
    SDL_GameController *pad = pads[player];
    for (int i = 0; i < BUTTONS; i++)
        for (int j = 0; j < MAX_BINDINGS; j++) {
            int key = settings.keys[player][i][j], button = settings.pads[i][j];
            if (key && k[key] && !(alt && key == SDL_SCANCODE_RETURN)) b |= 1 << i;
            if (pad && button >= 0 && SDL_GameControllerGetButton(pad, button)) b |= 1 << i;
        }
    if (pad) {
        int ax = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTX);
        int ay = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTY);
        b |= (ay < -16000) << 4 | (ay > 16000) << 5 | (ax < -16000) << 6 | (ax > 16000) << 7;
    }
    /* no opposing directions */
    if ((b & 0x30) == 0x30) b &= ~0x30;
    if ((b & 0xC0) == 0xC0) b &= ~0xC0;
    return b;
}

static int load_replay(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char line[256], buf[64];
    long n;
    while (fgets(line, sizeof line, f))         /* "<frames> <buttons>", # comments */
        if (line[0] != '#' && sscanf(line, "%ld %63s", &n, buf) == 2) input_add(parse_buttons(buf), n);
    fclose(f);
    return 1;
}

static void next_input(void) {
    uint32_t b = 0;
    if (frame_no <= input_len) b = input_log[frame_no - 1];
    else if (!opt_headless) b = live_input(0) | (uint32_t)live_input(1) << 16;
    pad_state[0] = b;
    pad_state[1] = b >> 16;
    if (record_f) {
        if (b != record_last) { record_flush(); record_last = b; }
        record_run++;
    }
}

static void open_pad(int index) {
    for (int p = 0; p < 2; p++)
        if (!pads[p] && SDL_IsGameController(index)) { pads[p] = SDL_GameControllerOpen(index); return; }
}
static void close_pad(SDL_JoystickID id) {
    for (int p = 0; p < 2; p++)
        if (pads[p] && pads[p] == SDL_GameControllerFromInstanceID(id)) { SDL_GameControllerClose(pads[p]); pads[p] = NULL; }
}

size_t io_state(uint8_t *buf, int save) {
    size_t o = 0;
    STATE_FIELD(buf, o, save, frame_no);
    STATE_FIELD(buf, o, save, pad_state);
    return o;
}

/* ---- battery save ---- */
static void find_data_dir(void) {
    char probe[1040];
    char *dir = SDL_GetBasePath();
    snprintf(data_dir, sizeof data_dir, "%s", dir ? dir : "");
    SDL_free(dir);
    snprintf(probe, sizeof probe, "%s" NAME ".tmp", data_dir);
    FILE *f = fopen(probe, "wb");
    if (f) {
        fclose(f);
        remove(probe);
    } else if ((dir = SDL_GetPrefPath(NAME, NAME))) {   /* read-only folder */
        snprintf(data_dir, sizeof data_dir, "%s", dir);
        SDL_free(dir);
    }
    snprintf(quick_save_path, sizeof quick_save_path, "%s" NAME ".state", data_dir);
}

/* The rest of this memory is what the game works with; the start clears it. */
#define SAVE_FROM 0x1F00
static char sram_path[1040];
static uint8_t sram_saved[BWRAM_SIZE];  /* what the file holds, or gets now */
static SDL_Thread *sram_thread;         /* the disk can take longer than a frame */
static SDL_atomic_t sram_written;
static int sram_failed;

static int sram_write(void) {
    char tmp[1060];
    snprintf(tmp, sizeof tmp, "%s.tmp", sram_path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return 0;
    int ok = fwrite(sram_saved, 1, sizeof sram_saved, f) == sizeof sram_saved;
    ok = fclose(f) == 0 && ok;
    if (!ok) { remove(tmp); return 0; }
#ifdef _WIN32
    return MoveFileExA(tmp, sram_path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    return rename(tmp, sram_path) == 0;
#endif
}
static int sram_writer(void *unused) {
    (void)unused;
    int ok = sram_write();
    SDL_AtomicSet(&sram_written, 1);
    return ok;
}
static void sram_result(int ok) {
    if (!ok && !sram_failed) fprintf(stderr, "cannot write battery save %s\n", sram_path);
    sram_failed = !ok;
}
/* wait: return only when the file is complete */
static void sram_flush(int wait) {
    if (!sram_path[0]) return;
    if (sram_thread && (wait || SDL_AtomicGet(&sram_written))) {
        int ok;
        SDL_WaitThread(sram_thread, &ok);
        sram_thread = NULL;
        sram_result(ok);
    }
    if (sram_thread || (!sram_failed && !memcmp(sram_saved + SAVE_FROM, bwram + SAVE_FROM, BWRAM_SIZE - SAVE_FROM))) return;
    memcpy(sram_saved, bwram, sizeof bwram);
    SDL_AtomicSet(&sram_written, 0);
    if (!wait) sram_thread = SDL_CreateThread(sram_writer, "save", NULL);
    if (!sram_thread) sram_result(sram_write());
}
static void sram_load(void) {
    memset(bwram, 0, sizeof bwram);
    if (opt_sram) snprintf(sram_path, sizeof sram_path, "%s", opt_sram);
    else if (!opt_headless) snprintf(sram_path, sizeof sram_path, "%s" NAME ".srm", data_dir);
    if (sram_path[0]) {
        FILE *f = fopen(sram_path, "rb");
        if (f) {
            if (fread(bwram, 1, sizeof bwram, f) != sizeof bwram) fprintf(stderr, "battery save %s is incomplete\n", sram_path);
            fclose(f);
        }
    }
    memcpy(sram_saved, bwram, sizeof bwram);
}

/* ---- output helpers ---- */
static void save_bmp(const char *path) {
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormatFrom(wide_width > PIC_W ? wide_fb : framebuffer, wide_width, PIC_H, 32, wide_width * 4, SDL_PIXELFORMAT_XRGB8888);
    if (!s) return;
    if (SDL_SaveBMP(s, path)) fprintf(stderr, "cannot write %s\n", path);
    SDL_FreeSurface(s);
}

static void wav_header(FILE *f, uint32_t n) {
    uint32_t rate = APU_RATE, bytes = n * 4;
    uint8_t h[44] = {'R','I','F','F',0,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,1,0,2,0,
                     0,0,0,0,0,0,0,0,4,0,16,0,'d','a','t','a',0,0,0,0};
    uint32_t riff = 36 + bytes, brate = rate * 4;
    memcpy(h + 4, &riff, 4); memcpy(h + 24, &rate, 4); memcpy(h + 28, &brate, 4); memcpy(h + 40, &bytes, 4);
    fseek(f, 0, SEEK_SET);
    fwrite(h, 1, 44, f);
    fseek(f, 0, SEEK_END);
}

static uint32_t hash_words(const void *data, size_t bytes) {
    const uint32_t *p = data;
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < bytes / 4; i++) { h ^= p[i]; h *= 16777619u; h ^= h >> 15; }
    return h;
}

/* iram, bwram, wram, video memory: tools read it */
static void dump_memory(const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) { fprintf(stderr, "cannot write %s\n", path); return; }
    fwrite(iram, 1, sizeof iram, f);
    fwrite(bwram, 1, sizeof bwram, f);
    fwrite(wram, 1, sizeof wram, f);
    uint8_t *b = malloc(ppu_state(NULL, 1));
    fwrite(b, 1, ppu_state(b, 1), f);
    free(b);
    fclose(f);
}

void runtime_shutdown(void) {
    if (opt_coverage && !coverage_write(opt_coverage)) fprintf(stderr, "cannot write %s\n", opt_coverage);
    if (opt_misses && !misses_write(opt_misses)) fprintf(stderr, "cannot write %s\n", opt_misses);
    opt_coverage = opt_misses = NULL;
    sram_flush(1);
    record_flush();
    if (record_f) fclose(record_f);
    if (ramlog_f) fclose(ramlog_f);
    if (pace_log) fclose(pace_log);
    if (compare_f) fclose(compare_f);
    if (watch_f) fclose(watch_f);
    if (wav_f) { wav_header(wav_f, wav_samples); fclose(wav_f); }
    record_f = ramlog_f = wav_f = pace_log = compare_f = watch_f = NULL;
    if (audio_dev) SDL_CloseAudioDevice(audio_dev);
    SDL_Quit();
}

/* ---- pace ---- */
/* The picture sets the pace: on a display near 60 Hz one frame per refresh, else
 * a timer at the speed of the SNES. The sound is stretched by at most 0.5% to
 * stay in step, so its queue neither runs dry nor grows. */
#define SNES_HZ 60.0988
#define QUEUE_TARGET (APU_RATE / 60 * 3)    /* samples */
static int vsync;               /* SDL_RenderPresent waits for the display */

static void choose_vsync(void) {
    SDL_DisplayMode m;
    int d = SDL_GetWindowDisplayIndex(win);
    int want = !opt_fast && d >= 0 && SDL_GetCurrentDisplayMode(d, &m) == 0 && m.refresh_rate >= 59 && m.refresh_rate <= 61;
    if (want == vsync) return;
    if (SDL_RenderSetVSync(ren, want) != 0) want = 0;
    vsync = want;
}

static void take_audio(void) {
    static int16_t buf[4096 * 2];
    int n, queued = audio_dev ? SDL_GetQueuedAudioSize(audio_dev) / 4 : 0;
    while ((n = apu_take_samples(buf, 4096)) > 0) {
        if (wav_f) { fwrite(buf, 4, n, wav_f); wav_samples += n; }
        if (settings.volume < 100) for (int i = 0; i < n * 2; i++) buf[i] = buf[i] * settings.volume / 100;
        /* far behind (the window was held or hidden): skip instead of lagging */
        if (audio_dev && queued < QUEUE_TARGET * 4) SDL_QueueAudio(audio_dev, buf, n * 4);
    }
    if (!audio_dev || opt_fast) return;
    if (queued == 0) {          /* start or gap: silence first, so it cannot run dry again at once */
        static const int16_t silence[QUEUE_TARGET * 2];
        SDL_QueueAudio(audio_dev, silence, sizeof silence);
        return;
    }
    static double level = QUEUE_TARGET;         /* smoothed: the device takes blocks */
    level += (queued - level) / 32;
    double error = (QUEUE_TARGET - level) / QUEUE_TARGET;
    apu_stretch = 1 + 0.005 * SDL_clamp(error, -1, 1);
}

static void pace(void) {
    static uint64_t next;
    if (opt_fast) return;
    uint64_t freq = SDL_GetPerformanceFrequency(), now = SDL_GetPerformanceCounter();
    /* with vsync only a safety limit, for when the display does not hold us back */
    uint64_t frame = (uint64_t)(freq / (vsync ? 64.0 : SNES_HZ));
    if (vsync ? now >= next : now > next + frame * 4) next = now;
    while ((now = SDL_GetPerformanceCounter()) < next)
        if (next - now > freq / 500) SDL_Delay((Uint32)((next - now) * 1000 / freq - 1));
    next += frame;
}

/* ---- window ---- */
static SDL_Texture *big;        /* picture enlarged by a whole number, then fitted smoothly */
static int big_w, big_h;

static int opt_original;
/* for the pictures that come now, so what is shown was made for the shape the window had */
static void choose_width(int ww, int wh) {
    int w = PIC_W;
    if (opt_original) w = PIC_W;
    else if (settings.aspect_w == 0) w = (PIC_H * ww + wh - 1) / wh;
    else if (settings.aspect_w > 0) w = (PIC_H * settings.aspect_w + settings.aspect_h - 1) / settings.aspect_h;
    wide_set_width((SDL_clamp(w, PIC_W, WIDE_MAX) + 1) & ~1);
}

static void present(void) {
    static int tex_w;
    int ww, wh;
    SDL_GetRendererOutputSize(ren, &ww, &wh);
    if (ww < 1 || wh < 1) return;
    if (tex && tex_w != wide_width) { SDL_DestroyTexture(tex); tex = NULL; }
    tex_w = wide_width;
    if (!tex) {
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
        tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, wide_width, PIC_H);
    }
    SDL_UpdateTexture(tex, NULL, wide_width > PIC_W ? wide_fb : framebuffer, wide_width * 4);
    /* the width is rounded up: up to 2 columns may be cut off */
    double scale = SDL_min((double)wh / PIC_H, (double)ww / (wide_width - (wide_width > PIC_W ? 2 : 0)));
    int whole = SDL_max((int)SDL_ceil(scale - 0.001), 1), w = wide_width * whole, h = PIC_H * whole;
    if (!big || big_w != w || big_h != h) {
        if (big) SDL_DestroyTexture(big);
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
        big = SDL_CreateTexture(ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_TARGET, w, h);
        big_w = w;
        big_h = h;
    }
    SDL_FRect dst = {0, 0, (float)(wide_width * scale), (float)(PIC_H * scale)};
    dst.x = (ww - dst.w) / 2;
    dst.y = (wh - dst.h) / 2;
    if (big && SDL_SetRenderTarget(ren, big) == 0) {
        SDL_RenderCopy(ren, tex, NULL, NULL);
        SDL_SetRenderTarget(ren, NULL);
        SDL_RenderClear(ren);
        SDL_RenderCopyF(ren, big, NULL, &dst);
    } else {
        SDL_RenderClear(ren);
        SDL_RenderCopyF(ren, tex, NULL, &dst);
    }
    if (opt_window_shot && frame_no == opt_frames) {
        SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, ww, wh, 32, SDL_PIXELFORMAT_XRGB8888);
        if (s && SDL_RenderReadPixels(ren, NULL, SDL_PIXELFORMAT_XRGB8888, s->pixels, s->pitch) == 0) SDL_SaveBMP(s, opt_window_shot);
        SDL_FreeSurface(s);
    }
    SDL_RenderPresent(ren);
    choose_width(ww, wh);
    if (pace_log)
        fprintf(pace_log, "%ld %.3f %u\n", frame_no, SDL_GetPerformanceCounter() * 1000.0 / SDL_GetPerformanceFrequency(),
                audio_dev ? SDL_GetQueuedAudioSize(audio_dev) / 4 : 0);
}

static void set_fullscreen(int on) {
    settings.fullscreen = on;
    SDL_SetWindowFullscreen(win, on ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    SDL_ShowCursor(on ? SDL_DISABLE : SDL_ENABLE);
}

/* With text enlarged to 125 % and so on, Windows would enlarge the finished
 * picture too, and blur it. SDL has no working setting against that. */
static void use_real_pixels(void) {
#ifdef _WIN32
    HMODULE user = GetModuleHandleA("user32.dll");
    BOOL (WINAPI *set)(HANDLE) = user ? (BOOL (WINAPI *)(HANDLE))(void *)GetProcAddress(user, "SetProcessDpiAwarenessContext") : NULL;
    if (!set || !set((HANDLE)-4)) SetProcessDPIAware();     /* -4 = per monitor, version 2: from Windows 10 on */
#endif
}
static int screen_dpi(void) {   /* 96 at 100 % */
#ifdef _WIN32
    HDC dc = GetDC(NULL);
    int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc) ReleaseDC(NULL, dc);
    return dpi;
#else
    return 96;
#endif
}

static void open_window(void) {
    int h = PIC_H * settings.scale * screen_dpi() / 96, w = h * 16 / 9;
    if (settings.aspect_w > 0) w = h * settings.aspect_w / settings.aspect_h;
    else if (settings.aspect_w < 0 || opt_original) w = PIC_W * settings.scale * screen_dpi() / 96;
    if (opt_window_w) { w = opt_window_w; h = opt_window_h; }
    win = SDL_CreateWindow(TITLE, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w, h, SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!win) fatal("cannot open a window: %s", SDL_GetError());
    SDL_SetWindowMinimumSize(win, PIC_W, PIC_H);
    SDL_SetHint(SDL_HINT_RENDER_DRIVER, "direct3d11");      /* more even than SDL's first choice, Direct3D 9 */
    ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_TARGETTEXTURE);
    if (!ren) ren = SDL_CreateRenderer(win, -1, 0);
    if (!ren) fatal("cannot draw in the window: %s", SDL_GetError());
    if (settings.fullscreen) set_fullscreen(1);
    choose_vsync();
    SDL_GetRendererOutputSize(ren, &w, &h);
    if (w > 0 && h > 0) choose_width(w, h);
}

void show_fatal(const char *fmt, va_list ap) {
    if (opt_headless || !win) return;
    char what[256], text[512];
    vsnprintf(what, sizeof what, fmt, ap);
    snprintf(text, sizeof text, "The game had to stop: %s", what);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, TITLE, text, NULL);
}

static void handle_events(void) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) switch (e.type) {
    case SDL_QUIT: runtime_shutdown(); exit(0);
    case SDL_CONTROLLERDEVICEADDED: open_pad(e.cdevice.which); break;
    case SDL_CONTROLLERDEVICEREMOVED: close_pad(e.cdevice.which); break;
    case SDL_RENDER_TARGETS_RESET: case SDL_RENDER_DEVICE_RESET:
        if (big) SDL_DestroyTexture(big);
        if (tex) SDL_DestroyTexture(tex);
        big = tex = NULL;
        break;
    case SDL_KEYDOWN:
        if (e.key.repeat) break;
        switch (e.key.keysym.scancode) {
        case SDL_SCANCODE_ESCAPE: runtime_shutdown(); exit(0);
        case SDL_SCANCODE_RETURN: if (!(e.key.keysym.mod & KMOD_ALT)) break;    /* fallthrough */
        case SDL_SCANCODE_F11: set_fullscreen(!settings.fullscreen); break;
        case SDL_SCANCODE_F5: save_req = 1; break;
        case SDL_SCANCODE_F7: load_req = 1; break;
        default: break;
        }
    }
}

/* ---- frames ---- */
static FILE *open_output(const char *path, const char *mode) {
    FILE *f = fopen(path, mode);
    if (!f) { fprintf(stderr, "cannot open %s\n", path); exit(1); }
    return f;
}

static FILE *stats_f, *objects_f;
static long opt_check_from = -1;        /* the whole wide picture is drawn and compared from here on */
static uint8_t *place_of(uint32_t a) {      /* memory as the S-CPU sees it */
    if (a >= 0x7E0000 && a < 0x800000) return wram + (a & 0x1FFFF);
    if (a >= 0x3000 && a < 0x3800) return iram + (a & 0x7FF);
    if (a >= 0x6000 && a < 0x8000) return bwram + (a & 0x1FFF);
    return NULL;
}

void frame_complete(void) {
    frame_no++;
    if (trace_file && frame_no == trace_from) scpu_trace = open_output(trace_file, "w");
    if (scpu_trace && frame_no == trace_to) { fclose(scpu_trace); scpu_trace = NULL; }
    if (ramlog_f)
        fprintf(ramlog_f, "%ld %08X %08X %08X %llu %08X\n", frame_no, hash_words(iram, sizeof iram), hash_words(bwram, sizeof bwram),
                hash_words(wram, sizeof wram), (unsigned long long)scpu_time(),
                hash_words(framebuffer, sizeof framebuffer) ^ (wide_width > PIC_W && !wide_unseen ? hash_words(wide_fb, wide_width * PIC_H * 4) : 0));
    if (compare_f && frame_no >= opt_shots_from && (frame_no + 4) % compare_every <= 8) {     /* the format of tools/reference.lua */
        uint32_t h[4] = {frame_no, 1, PIC_W, PIC_H};
        fwrite(h, 4, 4, compare_f);
        fwrite(iram, 1, sizeof iram, compare_f);
        fwrite(bwram, 1, sizeof bwram, compare_f);
        fwrite(framebuffer, 1, sizeof framebuffer, compare_f);
    }
    if (stats_f) fprintf(stats_f, "%ld %d %d %d %d %d %d %d %d %d %ld %ld %ld\n", frame_no, bwram[0x1390], picture_state(), most_sprites, most_tiles, (iram[0x21] | iram[0x22] << 8),
                         wide_view.in_room, wide_view.at, wide_misfits, wide_nsprites, wide_differ, wide_excused, wide_full);
    if (objects_f) wide_log(objects_f, frame_no);
    if (watch_f) {
        fprintf(watch_f, "%ld", frame_no);
        for (int i = 0; i < nwatched; i++) fprintf(watch_f, " %d", *place_of(watched[i]) | *place_of(watched[i] + 1) << 8);
        fputc('\n', watch_f);
    }
    for (int i = 0; i < npokes; i++)
        if (frame_no >= pokes[i].from && frame_no <= pokes[i].to) *place_of(pokes[i].addr) = pokes[i].val;
    if (opt_shot_file && frame_no == opt_shot_frame) save_bmp(opt_shot_file);
    if (opt_shot_dir && opt_shot_every && frame_no >= opt_shots_from && frame_no % opt_shot_every == 0) {
        char path[512];
        snprintf(path, sizeof path, "%s/frame%06ld.bmp", opt_shot_dir, frame_no);
        save_bmp(path);
    }
    /* a late picture is kept for some frames, so begin a little earlier */
    wide_unseen = opt_headless && !(opt_check_from >= 0 && frame_no >= opt_check_from) && !(frame_no >= opt_shot_frame - 20 && frame_no < opt_shot_frame) &&
                  !(opt_shot_every && frame_no >= opt_shots_from - 20 && frame_no % opt_shot_every >= opt_shot_every - 20);
    if (!opt_headless) {
        handle_events();
        if (frame_no % 32 == 0) choose_vsync();     /* the window may have moved */
    }
    take_audio();
    if (!opt_headless) {
        pace();
        present();
    }
    if (frame_no % 32 == 0) sram_flush(0);
    next_input();
    boundary_pending = 1;
    if (opt_frames >= 0 && frame_no >= opt_frames) {
        if (opt_dump_file) dump_memory(opt_dump_file);
        runtime_shutdown();
        exit(0);
    }
}

void frame_boundary(void) {
    if (load_req) {
        load_req = 0;
        uint8_t *b = state_load_file(quick_save_path);
        if (b) state_restore(b);    /* does not return (the buffer is lost, once per load) */
        fprintf(stderr, "no save state in %s\n", quick_save_path);
    }
    if (opt_save_file && frame_no >= opt_save_at) {
        if (!state_save_file(opt_save_file)) fatal("cannot write %s", opt_save_file);
        opt_save_file = NULL;
    }
    if (save_req) {
        save_req = 0;
        fprintf(stderr, state_save_file(quick_save_path) ? "state saved to %s\n" : "cannot save %s\n", quick_save_path);
    }
}

static void usage(void) {
    fprintf(stderr,
            "usage: super-star [options]\n"
            "  --headless          no window or sound, as fast as possible\n"
            "  --fast              no frame pacing\n"
            "  --frames N          exit after N frames\n"
            "  --scale N           window height in steps of 224\n"
            "  --window WxH        window size in pixels\n"
            "  --window-shot FILE  save the window contents at the last frame (needs --frames)\n"
            "  --replay FILE       play inputs (lines: <frames> <buttons BYsSUDLRAXlr or .>[/second player])\n"
            "  --record FILE       record inputs\n"
            "  --sram FILE         battery save (default: super-star.srm next to the exe; none if headless)\n"
            "  --shot N FILE       BMP of frame N\n"
            "  --shots DIR K       BMP of every K-th frame\n"
            "  --shots-from N      ...starting with frame N\n"
            "  --wav FILE          write the sound to a file\n"
            "  --ramlog FILE       per frame: hashes of the memories, time, hash of the picture (and the wide one, see --check-wide)\n"
            "  --compare FILE K    memory of the SA-1 and pictures up to 4 frames around every K-th, for tools/reference.py\n"
            "  --trace-scpu FROM-TO FILE  every instruction of the S-CPU in these frames\n"
            "  --watch ADDR,... FILE  per frame: the 16-bit values there\n"
            "  --original          with the slowdown and the missing sprites of the console\n"
            "  --aspect SHAPE      window, original or W:H (overrides super-star.ini)\n"
            "  --wide N            headless picture width in pixels, 256 (original) to 598\n"
            "  --stats FILE        per frame: mode, picture new (1), late (0) or none meant (2), most sprites and tiles on a line,\n"
            "                      end of the sprite list, for the wide picture: is it a room, where the original begins, tiles\n"
            "                      that differ from the map, additional sprites\n"
            "  --check-wide N      count in --stats what is different in the middle of the wide picture from frame N on\n"
            "  --object-log FILE   per frame: mode, width, place of the original picture, room, and the objects, for tools/appear.py\n"
            "  --interp            interpret everything instead of using the recompiled code\n"
            "  --coverage FILE     what ran, for tools/disasm.py (with --interp)\n"
            "  --misses FILE       where recompiled code was missing\n"
            "  --dump FILE         all memory at the last frame (needs --frames)\n"
            "  --poke ADDR=VAL[@FROM-TO]  force a byte (hex) in every frame, or in some (decimal)\n"
            "  --save-at N FILE    write a save state at frame N\n"
            "  --load FILE         start from a save state\n"
            "  --pace-log FILE     when each frame was shown\n"
            "  -v                  verbose\n"
            "F11 or Alt+Enter = full screen, F5 = quick save, F7 = load, Esc = quit; keys: see super-star.ini\n");
    exit(2);
}

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
#define IS(name, n) (!strcmp(a, name) && (i + (n) < argc || (usage(), 0)))
        if (IS("--headless", 0)) opt_headless = 1;
        else if (IS("--fast", 0)) opt_fast = 1;
        else if (IS("-v", 0)) verbose = 1;
        else if (IS("--frames", 1)) opt_frames = atol(argv[++i]);
        else if (IS("--scale", 1)) opt_scale = atoi(argv[++i]);
        else if (IS("--window", 1)) { if (sscanf(argv[++i], "%dx%d", &opt_window_w, &opt_window_h) != 2) usage(); }
        else if (IS("--window-shot", 1)) opt_window_shot = argv[++i];
        else if (IS("--replay", 1)) opt_replay = argv[++i];
        else if (IS("--record", 1)) record_f = open_output(argv[++i], "w");
        else if (IS("--sram", 1)) opt_sram = argv[++i];
        else if (IS("--shot", 2)) { opt_shot_frame = atol(argv[++i]); opt_shot_file = argv[++i]; }
        else if (IS("--shots", 2)) { opt_shot_dir = argv[++i]; opt_shot_every = atoi(argv[++i]); }
        else if (IS("--shots-from", 1)) opt_shots_from = atol(argv[++i]);
        else if (IS("--wav", 1)) { wav_f = open_output(argv[++i], "wb"); wav_header(wav_f, 0); }
        else if (IS("--ramlog", 1)) ramlog_f = open_output(argv[++i], "w");
        else if (IS("--compare", 2)) { compare_f = open_output(argv[++i], "wb"); compare_every = atoi(argv[++i]); if (compare_every < 1) usage(); }
        else if (IS("--trace-scpu", 2)) { if (sscanf(argv[++i], "%ld-%ld", &trace_from, &trace_to) != 2) usage(); trace_file = argv[++i]; }
        else if (IS("--watch", 2)) {
            for (char *a = strtok(argv[++i], ","); a; a = strtok(NULL, ",")) {
                uint32_t at = strtoul(a, NULL, 16);
                if (nwatched >= 16 || !place_of(at) || !place_of(at + 1)) usage();
                watched[nwatched++] = at;
            }
            watch_f = open_output(argv[++i], "w");
        }
        else if (IS("--interp", 0)) opt_interp = 1;
        else if (IS("--aspect", 1)) opt_aspect = argv[++i];
        else if (IS("--wide", 1)) opt_wide = atoi(argv[++i]);
        else if (IS("--original", 0)) opt_original = 1;
        else if (IS("--coverage", 1)) { opt_coverage = argv[++i]; opt_interp = 1; coverage_init(); }
        else if (IS("--misses", 1)) { opt_misses = argv[++i]; misses_init(); }
        else if (IS("--object-log", 1)) objects_f = open_output(argv[++i], "w");
        else if (IS("--check-wide", 1)) opt_check_from = atol(argv[++i]);
        else if (IS("--stats", 1)) { stats_f = open_output(argv[++i], "w"); counting_sprites = 1; }
        else if (IS("--dump", 1)) opt_dump_file = argv[++i];
        else if (IS("--pace-log", 1)) pace_log = open_output(argv[++i], "w");
        else if (IS("--save-at", 2)) { opt_save_at = atol(argv[++i]); opt_save_file = argv[++i]; }
        else if (IS("--load", 1)) opt_load_file = argv[++i];
        else if (IS("--poke", 1)) {
            unsigned addr, val;
            const char *spec = argv[++i], *at = strchr(spec, '@');
            long from = 0, to = 0x7FFFFFFF;
            if (sscanf(spec, "%x=%x", &addr, &val) != 2 || npokes >= MAX_POKES || !place_of(addr)) usage();
            if (at && sscanf(at + 1, "%ld-%ld", &from, &to) != 2) usage();
            pokes[npokes].addr = addr; pokes[npokes].val = val;
            pokes[npokes].from = from; pokes[npokes++].to = to;
        }
        else usage();
    }
    if (opt_replay && !load_replay(opt_replay)) { fprintf(stderr, "cannot open %s\n", opt_replay); return 1; }

    SDL_SetMainReady();
    settings.volume = 100;
    settings.steady = settings.all_sprites = 1;
    if (opt_headless) {
        SDL_Init(0);
        if (opt_wide) wide_set_width(SDL_clamp(opt_wide, PIC_W, WIDE_MAX) & ~1);
    }
    else {
        use_real_pixels();
        if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) < 0) { fprintf(stderr, "SDL_Init: %s\n", SDL_GetError()); return 1; }
        find_data_dir();
        char ini[1040];
        snprintf(ini, sizeof ini, "%s" NAME ".ini", data_dir);
        settings_load(ini);
        if (opt_scale) settings.scale = opt_scale;
        if (opt_aspect && !settings_aspect(opt_aspect)) usage();
        open_window();
        SDL_AudioSpec want = {.freq = APU_RATE, .format = AUDIO_S16SYS, .channels = 2, .samples = 512}, have;
        audio_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
        if (audio_dev) SDL_PauseAudioDevice(audio_dev, 0);
        else fprintf(stderr, "no sound: %s\n", SDL_GetError());
    }
    steady = settings.steady && !opt_original;
    all_sprites = settings.all_sprites && !opt_original;
    apu_silent = opt_headless && !wav_f;
    sa1_reset();
    native_init();
    scpu_reset();
    ppu_reset();
    apu_reset();
    sram_load();
    if (opt_load_file) {
        uint8_t *b = state_load_file(opt_load_file);
        if (!b) { fprintf(stderr, "cannot load state %s\n", opt_load_file); return 1; }
        if (!setjmp(top_jmp)) state_restore(b);
    }
    sa1_run();
}
