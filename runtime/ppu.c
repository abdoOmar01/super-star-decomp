/* Picture: registers and memory of the PPU, and a renderer that makes one line at a time. */
#include <string.h>
#include "snes.h"
#include "runtime.h"
#include "ppu.h"
#include "wide.h"

ppu_regs_t ppu;
uint16_t vram[0x8000], cgram[256];
uint8_t oam[544];
uint32_t framebuffer[PIC_W * PIC_H];

static struct {
    uint16_t vram_address, vram_buffer;
    uint8_t vmain;
    uint16_t oam_address, oam_reload;           /* in bytes; 9 bits in words */
    uint8_t oam_first, oam_low;                 /* the first sprite is not number 0 */
    uint8_t cg_address, cg_high, cg_low;
    uint8_t scroll_latch, scroll_latch_h, m7_latch;
    uint16_t h_latch, v_latch;
    uint8_t h_high, v_high, latched;
    uint8_t over;                               /* too many sprites on a line: $213E */
} io;

void ppu_reset(void) {
    memset(&ppu, 0, sizeof ppu);
    memset(&io, 0, sizeof io);
    memset(vram, 0, sizeof vram);
    memset(cgram, 0, sizeof cgram);
    memset(oam, 0, sizeof oam);
    ppu.inidisp = 0x80;
}

size_t ppu_state(uint8_t *buf, int save) {
    size_t o = 0;
    STATE_FIELD(buf, o, save, ppu);
    STATE_FIELD(buf, o, save, io);
    STATE_FIELD(buf, o, save, vram);
    STATE_FIELD(buf, o, save, cgram);
    STATE_FIELD(buf, o, save, oam);
    STATE_FIELD(buf, o, save, framebuffer);
    return o;
}

/* ---- registers ---- */
static uint16_t vram_at(void) {
    uint16_t a = io.vram_address;
    switch (io.vmain >> 2 & 3) {
    case 1: a = (a & 0xFF00) | (a & 0x1F) << 3 | (a >> 5 & 7); break;
    case 2: a = (a & 0xFE00) | (a & 0x3F) << 3 | (a >> 6 & 7); break;
    case 3: a = (a & 0xFC00) | (a & 0x7F) << 3 | (a >> 7 & 7); break;
    }
    return a & 0x7FFF;
}
static void vram_next(void) {
    static const uint8_t steps[4] = {1, 32, 128, 128};
    io.vram_address += steps[io.vmain & 3];
}

static void latch_position(void) {
    io.h_latch = scan_dot();
    io.v_latch = scan_line();
    io.latched = 0x40;
}

static void oam_restart(void) {
    io.oam_address = (io.oam_reload & 0x1FF) << 1;
    io.oam_first = io.oam_reload & 0x8000 ? io.oam_reload >> 1 & 0x7F : 0;
}

/* line 225: the address for sprites goes back to where the game had set it */
void ppu_vblank(void) {
    if (!(ppu.inidisp & 0x80)) oam_restart();
}

void ppu_write(uint16_t a, uint8_t v) {
    switch (a & 0xFF) {
    case 0x00: ppu.inidisp = v; break;
    case 0x01: ppu.obsel = v; break;
    case 0x02: io.oam_reload = (io.oam_reload & 0xFF00) | v; oam_restart(); break;
    case 0x03: io.oam_reload = (io.oam_reload & 0xFF) | v << 8; oam_restart(); break;
    case 0x04: {
        uint16_t at = io.oam_address & 0x3FF;
        if (at >= 0x200) oam[0x200 | (at & 0x1F)] = v;
        else if (at & 1) { oam[at - 1] = io.oam_low; oam[at] = v; }
        if (!(at & 1)) io.oam_low = v;
        io.oam_address = (at + 1) & 0x3FF;
        break;
    }
    case 0x05: ppu.bgmode = v; break;
    case 0x06: ppu.mosaic = v; break;
    case 0x07: case 0x08: case 0x09: case 0x0A: ppu.bgsc[(a & 0xFF) - 7] = v; break;
    case 0x0B: case 0x0C: ppu.bgnba[(a & 0xFF) - 0x0B] = v; break;
    case 0x0D:
        ppu.m7hofs = (int16_t)((v << 8 | io.m7_latch) << 3) >> 3;
        io.m7_latch = v;
        /* fallthrough */
    case 0x0F: case 0x11: case 0x13:
        ppu.hofs[((a & 0xFF) - 0x0D) >> 1] = (v << 8 | (io.scroll_latch & ~7) | (io.scroll_latch_h & 7)) & 0x3FF;
        io.scroll_latch = io.scroll_latch_h = v;
        break;
    case 0x0E:
        ppu.m7vofs = (int16_t)((v << 8 | io.m7_latch) << 3) >> 3;
        io.m7_latch = v;
        /* fallthrough */
    case 0x10: case 0x12: case 0x14:
        ppu.vofs[((a & 0xFF) - 0x0E) >> 1] = (v << 8 | io.scroll_latch) & 0x3FF;
        io.scroll_latch = v;
        break;
    case 0x15: io.vmain = v; break;
    case 0x16: io.vram_address = (io.vram_address & 0xFF00) | v; io.vram_buffer = vram[vram_at()]; break;
    case 0x17: io.vram_address = (io.vram_address & 0xFF) | v << 8; io.vram_buffer = vram[vram_at()]; break;
    case 0x18: { uint16_t *w = &vram[vram_at()]; *w = (*w & 0xFF00) | v; if (!(io.vmain & 0x80)) vram_next(); break; }
    case 0x19: { uint16_t *w = &vram[vram_at()]; *w = (*w & 0xFF) | v << 8; if (io.vmain & 0x80) vram_next(); break; }
    case 0x1A: ppu.m7sel = v; break;
    case 0x1B: case 0x1C: case 0x1D: case 0x1E:
        ppu.m7[(a & 0xFF) - 0x1B] = v << 8 | io.m7_latch;
        io.m7_latch = v;
        break;
    case 0x1F: ppu.m7x = (int16_t)((v << 8 | io.m7_latch) << 3) >> 3; io.m7_latch = v; break;
    case 0x20: ppu.m7y = (int16_t)((v << 8 | io.m7_latch) << 3) >> 3; io.m7_latch = v; break;
    case 0x21: io.cg_address = v; io.cg_high = 0; break;
    case 0x22:
        if (io.cg_high) cgram[io.cg_address++] = (v & 0x7F) << 8 | io.cg_low;
        else io.cg_low = v;
        io.cg_high ^= 1;
        break;
    case 0x23: case 0x24: case 0x25: ppu.wsel[(a & 0xFF) - 0x23] = v; break;
    case 0x26: case 0x27: case 0x28: case 0x29: ppu.wh[(a & 0xFF) - 0x26] = v; break;
    case 0x2A: ppu.wbglog = v; break;
    case 0x2B: ppu.wobjlog = v; break;
    case 0x2C: ppu.tm = v; break;
    case 0x2D: ppu.ts = v; break;
    case 0x2E: ppu.tmw = v; break;
    case 0x2F: ppu.tsw = v; break;
    case 0x30: ppu.cgwsel = v; break;
    case 0x31: ppu.cgadsub = v; break;
    case 0x32:
        for (int i = 0; i < 3; i++)
            if (v & 0x20 << i) ppu.fixed = (ppu.fixed & ~(31 << i * 5)) | (v & 31) << i * 5;
        break;
    case 0x33: ppu.setini = v; break;
    }
}

uint8_t ppu_read(uint16_t a) {
    uint8_t v;
    switch (a & 0xFF) {
    case 0x34: case 0x35: case 0x36: return (ppu.m7[0] * (int8_t)(ppu.m7[1] >> 8)) >> ((a & 0xFF) - 0x34) * 8;
    case 0x37: latch_position(); return 0;
    case 0x38: {
        uint16_t at = io.oam_address & 0x3FF;
        io.oam_address = (at + 1) & 0x3FF;
        return oam[at < 0x200 ? at : 0x200 | (at & 0x1F)];
    }
    case 0x39: v = io.vram_buffer; if (!(io.vmain & 0x80)) { io.vram_buffer = vram[vram_at()]; vram_next(); } return v;
    case 0x3A: v = io.vram_buffer >> 8; if (io.vmain & 0x80) { io.vram_buffer = vram[vram_at()]; vram_next(); } return v;
    case 0x3B:
        v = io.cg_high ? cgram[io.cg_address++] >> 8 : cgram[io.cg_address];
        io.cg_high ^= 1;
        return v;
    case 0x3C: v = io.h_high ? io.h_latch >> 8 : io.h_latch; io.h_high ^= 1; return v;
    case 0x3D: v = io.v_high ? io.v_latch >> 8 : io.v_latch; io.v_high ^= 1; return v;
    case 0x3E: return io.over | 1;
    case 0x3F: v = io.latched | 3 | (frame_no & 1) << 7; io.latched = io.h_high = io.v_high = 0; return v;
    }
    return 0;
}

/* ---- renderer ----
 * Every line is drawn for the main and the sub screen at the same time. Each
 * layer brings its depth; the highest one wins. x runs from x0 to x1, which
 * are 0 and 256 for the picture of the console. */
#define WIDEST 640
enum { BG1, BG2, BG3, BG4, OBJ, BACKDROP };
typedef struct {
    int x0, x1;
    uint16_t color[2][WIDEST];
    uint8_t depth[2][WIDEST], layer[2][WIDEST];
    uint8_t window[6][WIDEST];
} line_t;

/* In rooms, windows hide these columns at both edges, where the second layer may be out of date. The wide
 * picture shows them, and takes them from the map, too. */
#define HIDDEN 4
static inline int is_wide(const line_t *l) { return l->x0 != 0 || l->x1 != PIC_W; }

static void make_windows(line_t *l, const ppu_regs_t *r) {
    int n = l->x1 - l->x0, from[2], to[2], wide = is_wide(l);
    for (int w = 0; w < 2; w++) {
        from[w] = r->wh[w * 2];
        to[w] = r->wh[w * 2 + 1];
        if (!wide || from[w] > to[w]) continue;
        /* one within the hidden columns is meant to be none */
        if (to[w] < HIDDEN || from[w] > PIC_W - 1 - HIDDEN) { from[w] = 1; to[w] = 0; continue; }
        if (from[w] <= HIDDEN) from[w] = -WIDEST;       /* goes on beyond the edge */
        if (to[w] >= PIC_W - 1 - HIDDEN) to[w] = WIDEST;
    }
    for (int k = 0; k < 6; k++) {
        int sel = r->wsel[k >> 1] >> (k & 1) * 4 & 15;
        int logic = (k < 4 ? r->wbglog >> k * 2 : r->wobjlog >> (k - 4) * 2) & 3;
        if (!(sel & 10)) { memset(l->window[k], 0, n); continue; }
        for (int i = 0; i < n; i++) {
            int x = l->x0 + i;
            int a = (x >= from[0] && x <= to[0]) ^ (sel & 1), b = (x >= from[1] && x <= to[1]) ^ (sel >> 2 & 1), v;
            if (!(sel & 8)) v = a;
            else if (!(sel & 2)) v = b;
            else v = logic == 0 ? a | b : logic == 1 ? a & b : logic == 2 ? a ^ b : a ^ b ^ 1;
            l->window[k][i] = v;
        }
    }
}

static inline void put(line_t *l, const ppu_regs_t *r, int layer, int i, int depth, uint16_t color, int tag) {
    if ((r->tm >> layer & 1) && depth > l->depth[0][i] && !((r->tmw >> layer & 1) && l->window[layer][i])) {
        l->depth[0][i] = depth; l->color[0][i] = color; l->layer[0][i] = tag;
    }
    if ((r->ts >> layer & 1) && depth > l->depth[1][i] && !((r->tsw >> layer & 1) && l->window[layer][i])) {
        l->depth[1][i] = depth; l->color[1][i] = color; l->layer[1][i] = tag;
    }
}

static inline uint16_t direct_color(int c, int palette) {
    return (c & 7) << 2 | (palette & 1) << 1 | (c & 0x38) << 4 | (palette & 2) << 5 | (c & 0xC0) << 7 | (palette & 4) << 10;
}

uint16_t ppu_map_entry(const ppu_regs_t *r, int bg, int tx, int ty) {
    int sc = r->bgsc[bg], a = (sc & 0xFC) << 8 | (ty & 31) << 5 | (tx & 31);
    if ((sc & 1) && (tx & 32)) a += 0x400;
    if ((sc & 2) && (ty & 32)) a += sc & 1 ? 0x800 : 0x400;
    return vram[a & 0x7FFF];
}

static void draw_bg(line_t *l, const ppu_regs_t *r, int bg, int bits, int low, int high, int y) {
    if (!((r->tm | r->ts) >> bg & 1)) return;
    int mode = r->bgmode & 7, big = r->bgmode >> (4 + bg) & 1, size = (r->mosaic >> 4) + 1;
    int mosaic = (r->mosaic >> bg & 1) && size > 1, direct = bits == 8 && (r->cgwsel & 1);
    int base = (r->bgnba[bg >> 1] >> (bg & 1) * 4 & 15) << 12, colors = mode == 0 ? bg * 32 : 0;
    int per_tile = mode == 2 || mode == 4, wide = is_wide(l);
    if (mosaic) y = (y - 1) / size * size + 1;
    int own_at = 0;
    const uint8_t *own = wide && bits == 4 ? grow_pixels(r, bg, r->vofs[bg] + y, &own_at) : NULL;
    int cached = -1 << 20, cached_y = 0, priority = 0, palette = 0;
    uint8_t px[8] = {0};
    for (int i = 0; i < l->x1 - l->x0; i++) {
        int x = l->x0 + i;
        if (mosaic) x = x >= 0 ? x / size * size : -((size - 1 - x) / size) * size;
        if (own && (x < HIDDEN || x >= PIC_W - HIDDEN)) {
            int at = x + ((r->hofs[bg] + 16) & 255) - 16;       /* it may shake */
            at = own_at + (x < HIDDEN ? at : PIC_W - 1 - at);
            if (at >= 0 && at < own_at + HIDDEN) {
                if (own[at]) put(l, r, bg, i, low, cgram[own[at]], bg);
                continue;
            }
        }
        int h = r->hofs[bg], v = r->vofs[bg], hx = x + h;
        if (per_tile) {
            int column = (x + (h & 7)) >> 3;
            if (column > 0) {
                int tx = column - 1 + (r->hofs[2] >> 3), ty = r->vofs[2] >> 3;
                uint16_t eh = ppu_map_entry(r, 2, tx, ty), ev = mode == 2 ? ppu_map_entry(r, 2, tx, ty + 1) : 0;
                if (mode == 4 && (eh & 0x8000)) { ev = eh; eh = 0; }
                if (eh & 0x2000 << bg) hx = ((x + (h & 7)) & ~7) + (eh & 0x3F8) + ((x + (h & 7)) & 7);
                if (ev & 0x2000 << bg) v = ev & 0x3FF;
            }
        }
        int vy = v + y;
        if (hx >> 3 != cached || vy != cached_y || (wide && (x == HIDDEN || x == PIC_W - HIDDEN))) {
            cached = hx >> 3;
            cached_y = vy;
            uint16_t e = big || !wide || (x >= HIDDEN && x < PIC_W - HIDDEN) ? ppu_map_entry(r, bg, hx >> (3 + big), vy >> (3 + big)) : wide_tile(r, bg, hx, vy);
            int tile = e & 0x3FF, fx = e >> 14 & 1, fy = e >> 15;
            if (big) tile += ((hx >> 3 & 1) ^ fx) + ((vy >> 3 & 1) ^ fy) * 16;
            int row = fy ? 7 - (vy & 7) : vy & 7;
            const int a = base + (tile & 0x3FF) * bits * 4 + row;
            priority = e >> 13 & 1;
            palette = e >> 10 & 7;
            memset(px, 0, 8);
            for (int plane = 0; plane < bits; plane += 2) {
                uint16_t w = vram[(a + plane * 4) & 0x7FFF];
                if (!w) continue;
                for (int k = 0; k < 8; k++) {
                    int b = fx ? k : 7 - k;
                    px[k] |= ((w >> b & 1) | (w >> (b + 8) & 1) << 1) << plane;
                }
            }
        }
        int c = px[hx & 7];
        if (!c) continue;
        uint16_t color = direct ? direct_color(c, palette) : cgram[bits == 8 ? c : (colors + (palette << bits) + c) & 255];
        put(l, r, bg, i, priority ? high : low, color, bg);
    }
}

static inline int cut(int n) { return n & 0x2000 ? n | ~1023 : n & 1023; }

static void draw_mode7(line_t *l, const ppu_regs_t *r, int bg, int low, int high, int y) {
    if (!((r->tm | r->ts) >> bg & 1)) return;
    int size = (r->mosaic >> 4) + 1, mosaic = (r->mosaic >> bg & 1) && size > 1;
    if (mosaic) y = (y - 1) / size * size + 1;
    if (r->m7sel & 2) y = 255 - y;
    int a = r->m7[0], b = r->m7[1], c = r->m7[2], d = r->m7[3];
    int dx = cut(r->m7hofs - r->m7x), dy = cut(r->m7vofs - r->m7y);
    int px = (a * dx & ~63) + (b * dy & ~63) + (b * y & ~63) + r->m7x * 256;
    int py = (c * dx & ~63) + (d * dy & ~63) + (d * y & ~63) + r->m7y * 256;
    for (int i = 0; i < l->x1 - l->x0; i++) {
        int x = l->x0 + i;
        if (mosaic) x = x >= 0 ? x / size * size : -((size - 1 - x) / size) * size;
        if (r->m7sel & 1) x = 255 - x;
        int u = (px + a * x) >> 8, v = (py + c * x) >> 8, tile;
        int outside = (u | v) & ~1023;
        if (outside && r->m7sel >> 6 == 2) continue;
        u &= 1023;
        v &= 1023;
        tile = outside && r->m7sel >> 6 == 3 ? 0 : vram[(v >> 3) << 7 | u >> 3] & 255;
        int p = vram[tile << 6 | (v & 7) << 3 | (u & 7)] >> 8, priority = 0;
        if (bg == BG2) { priority = p >> 7; p &= 127; }
        if (!p) continue;
        put(l, r, bg, i, priority ? high : low, (r->cgwsel & 1) && bg == BG1 ? direct_color(p, 0) : cgram[p], bg);
    }
}

/* the lines of a sprite that is 8 << n pixels wide */
static const uint8_t obj_sizes[8][2][2] = {
    {{8, 8}, {16, 16}}, {{8, 8}, {32, 32}}, {{8, 8}, {64, 64}}, {{16, 16}, {32, 32}},
    {{16, 16}, {64, 64}}, {{32, 32}, {64, 64}}, {{16, 32}, {32, 64}}, {{16, 32}, {32, 32}}};

int counting_sprites, most_sprites, most_tiles;      /* wanted on one line of this picture */
static void count_sprites(const ppu_regs_t *r, int row) {
    const uint8_t (*sizes)[2] = obj_sizes[r->obsel >> 5];
    int count = 0, tiles = 0;
    for (int n = 0; n < 128; n++) {
        int bits = oam[512 + (n >> 2)] >> (n & 3) * 2, x = oam[n * 4] - (bits & 1) * 256;
        const uint8_t *size = sizes[bits >> 1 & 1];
        if (((row - oam[n * 4 + 1]) & 255) >= size[1] || (x <= -size[0] && x != -256)) continue;
        count++;
        for (int t = 0; t < size[0]; t += 8) if (x + t > -8 && x + t < PIC_W) tiles++;
    }
    if (count > most_sprites) most_sprites = count;
    if (tiles > most_tiles) most_tiles = tiles;
}

int all_sprites;                        /* no limit of 32, and 34 tiles, on a line */
/* the sprites of the wide picture are those of the console, which knows places from -256 on, and some more */
static void draw_sprites(line_t *l, const ppu_regs_t *r, int row, const uint8_t *depths) {
    struct { int16_t x; uint8_t w, h, line, tile, attr; } found[128 + MOST_FAR];
    static uint8_t color[WIDEST], priority[WIDEST];
    int wide = is_wide(l), x0 = l->x0, x1 = l->x1;
    int count = 0, tiles = 0, first = x1, end = x0;     /* the part of the line with sprites */
    int middle = (wide_width - PIC_W) / 2, fixed = x0 == -middle ? 0 : wide_view.fixed + x0, far = 0, over = 0;
    const uint8_t (*sizes)[2] = obj_sizes[r->obsel >> 5];
    int highest = sizes[0][1] > sizes[1][1] ? sizes[0][1] : sizes[1][1];
    for (int k = 0; k < 128 || (wide && far < wide_nsprites);) {
        int n = (io.oam_first + k) & 127, x, y, large, tile, attr;
        if (wide && far < wide_nsprites && (k == 128 || wide_sprites[far].before <= n)) {
            const far_sprite_t *f = &wide_sprites[far++];
            x = f->x + (f->fixed ? fixed : 0); y = f->y; large = f->large; tile = f->tile; attr = f->attr;
        } else {
            const uint8_t *o = oam + n * 4;
            k++;
            y = o[1];
            if (((row - y) & 255) >= highest) continue;
            int bits = oam[512 + (n >> 2)] >> (n & 3) * 2;
            x = o[0] - (bits & 1) * 256; large = bits >> 1 & 1; tile = o[2]; attr = o[3];
            if (wide && wide_fixed[n]) x += fixed;
        }
        int line = (row - y) & 255;
        const uint8_t *size = sizes[large];
        if (line >= size[1] || (x <= x0 - size[0] && (wide || x != -256))) continue;
        if (count == 32) { over |= 0x40; if (!all_sprites) break; }
        found[count].x = x; found[count].w = size[0]; found[count].h = size[1];
        found[count].line = line; found[count].tile = tile; found[count++].attr = attr;
        if (x < first) first = x;
        if (x + size[0] > end) end = x + size[0];
    }
    if (first < x0) first = x0;
    if (end > x1) end = x1;
    if (first < end) memset(color + first - x0, 0, end - first);
    /* the last one first: if there is no time for all, those in front are missing */
    while (count--) {
        int x = found[count].x, w = found[count].w, attr = found[count].attr;
        int line = attr & 0x80 ? found[count].h - 1 - found[count].line : found[count].line;
        int base = (r->obsel & 7) << 13;
        if (attr & 1) base += ((r->obsel >> 3 & 3) + 1) << 12;
        int top = ((found[count].tile >> 4) + (line >> 3)) & 15;
        for (int t = 0; t < w / 8; t++) {
            int left = x + t * 8;
            if (left <= x0 - 8 || left >= x1) continue;
            if (tiles++ == 34) { over |= 0x80; if (!all_sprites) { count = 0; break; } }
            int column = ((attr & 0x40 ? w / 8 - 1 - t : t) + found[count].tile) & 15;
            int a = base + (top << 4 | column) * 16 + (line & 7);
            uint16_t p = vram[a & 0x7FFF], q = vram[(a + 8) & 0x7FFF];
            if (!(p | q)) continue;
            for (int i = 0; i < 8; i++) {
                int at = left + i, b = attr & 0x40 ? i : 7 - i;
                if (at < x0 || at >= x1) continue;
                int c = (p >> b & 1) | (p >> (b + 8) & 1) << 1 | (q >> b & 1) << 2 | (q >> (b + 8) & 1) << 3;
                if (!c) continue;
                color[at - x0] = 128 + (attr >> 1 & 7) * 16 + c;
                priority[at - x0] = attr >> 4 & 3;
            }
        }
    }
    if (!wide) io.over |= over;         /* the game can see only this */
    for (int x = first - x0; x < end - x0; x++)     /* half of the palettes are left out of colour math */
        if (color[x]) put(l, r, OBJ, x, depths[priority[x]], cgram[color[x]], color[x] >= 192 ? OBJ : OBJ | 8);
}

static uint32_t rgb(uint16_t c, int light) {
    static uint8_t level[16][32];
    if (!level[15][31])
        for (int b = 1; b < 16; b++) for (int i = 0; i < 32; i++) level[b][i] = (i * b * 255 + 232) / 465;
    return (uint32_t)level[light][c & 31] << 16 | level[light][c >> 5 & 31] << 8 | level[light][c >> 10 & 31];
}

static inline uint16_t blend(uint16_t a, uint16_t b, int subtract, int half) {
    uint16_t out = 0;
    for (int s = 0; s < 15; s += 5) {
        int v = a >> s & 31, w = b >> s & 31;
        v = subtract ? v - w : v + w;
        if (v < 0) v = 0;
        if (half) v >>= 1;
        out |= (v > 31 ? 31 : v) << s;
    }
    return out;
}

static void finish_line(line_t *l, const ppu_regs_t *r, uint32_t *out) {
    int light = r->inidisp & 15, black = r->cgwsel >> 6, off = r->cgwsel >> 4 & 3;
    for (int i = 0; i < l->x1 - l->x0; i++) {
        int in = l->window[5][i], layer = l->layer[0][i];
        uint16_t c = l->color[0][i];
        int is_black = black == 3 || (black == 1 && !in) || (black == 2 && in);
        int plain = off == 3 || (off == 1 && !in) || (off == 2 && in);
        if (is_black) c = 0;
        if (!plain && layer < 8 && (r->cgadsub >> layer & 1)) {
            int use_sub = r->cgwsel >> 1 & 1, there = l->depth[1][i] > 0;
            uint16_t other = use_sub && there ? l->color[1][i] : r->fixed;
            c = blend(c, other, r->cgadsub >> 7, (r->cgadsub & 0x40) && !is_black && !(use_sub && !there));
        }
        out[i] = rgb(c, light);
    }
}

static void render(const ppu_regs_t *r, int row, int x0, int x1, uint32_t *out) {
    static line_t l;
    static const uint8_t obj_0[4] = {3, 6, 9, 12}, obj_1[4] = {2, 4, 7, 10}, obj_2[4] = {2, 4, 6, 8}, obj_7[4] = {2, 4, 6, 7};
    int n = x1 - x0, y = row + 1;
    if (r->inidisp & 0x80) { memset(out, 0, n * sizeof *out); return; }
    l.x0 = x0;
    l.x1 = x1;
    memset(l.depth, 0, sizeof l.depth);
    for (int i = 0; i < n; i++) {
        l.color[0][i] = cgram[0];
        l.color[1][i] = 0;
        l.layer[0][i] = l.layer[1][i] = BACKDROP;
    }
    make_windows(&l, r);
    switch (r->bgmode & 7) {
    case 0:
        draw_sprites(&l, r, row, obj_0);
        draw_bg(&l, r, BG1, 2, 8, 11, y);
        draw_bg(&l, r, BG2, 2, 7, 10, y);
        draw_bg(&l, r, BG3, 2, 2, 5, y);
        draw_bg(&l, r, BG4, 2, 1, 4, y);
        break;
    case 1:
        draw_sprites(&l, r, row, obj_1);
        draw_bg(&l, r, BG1, 4, 6, 9, y);
        draw_bg(&l, r, BG2, 4, 5, 8, y);
        draw_bg(&l, r, BG3, 2, 1, r->bgmode & 8 ? 11 : 3, y);
        break;
    case 7:
        draw_sprites(&l, r, row, obj_7);
        draw_mode7(&l, r, BG1, 3, 3, y);
        if (r->setini & 0x40) draw_mode7(&l, r, BG2, 1, 5, y);
        break;
    default: {
        /* 5 and 6 have twice as many columns; every second one is left out */
        static const uint8_t bits[8][2] = {{0}, {0}, {4, 4}, {8, 4}, {8, 2}, {4, 2}, {4, 0}, {0}};
        int m = r->bgmode & 7;
        draw_sprites(&l, r, row, obj_2);
        draw_bg(&l, r, BG1, bits[m][0], 3, 7, y);
        if (bits[m][1]) draw_bg(&l, r, BG2, bits[m][1], 1, 5, y);
    }
    }
    finish_line(&l, r, out);
}

void ppu_draw_line(int row) {
    if (row == 0) io.over = most_sprites = most_tiles = 0;
    if (counting_sprites && !(ppu.inidisp & 0x80) && (ppu.tm | ppu.ts) & 16) count_sprites(&ppu, row);
    render(&ppu, row, 0, PIC_W, framebuffer + row * PIC_W);
    wide_line(row);
}

void ppu_render(int row, int x0, int x1, uint32_t *out) { render(&ppu, row, x0, x1, out); }
