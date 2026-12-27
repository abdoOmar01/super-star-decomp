/* The wide picture: what the console shows, and more to the left and right of it.
 *
 * The game draws its picture as always. Its 256 columns are drawn again from the
 * same video memory, and what is beside them comes from the map of the room,
 * which lies in memory as a whole:
 *
 *   $7F:0000  blocks of layer 1, $3753 bytes per row, 24x24 pixels each
 *   $7F:3000  their tiles: 9 tables of $5A0 bytes, one for each place in a block
 *   $7E:8000  tiles of layer 2, $333A x $333C, repeated on all sides
 *
 * The game may already prepare the next room while the old one is still shown, so
 * a copy is made whenever it hands over a picture.
 */
#include <string.h>
#include "snes.h"
#include <stdlib.h>
#include "wide.h"

int wide_width = PIC_W;
uint32_t wide_fb[WIDE_MAX * PIC_H];
int wide_unseen;
long wide_differ, wide_excused, wide_full;
wide_view_t wide_view;
int wide_misfits;
far_sprite_t wide_sprites[MOST_FAR];
int wide_nsprites;
uint8_t wide_fixed[128];

#define EDGE 8                          /* at both ends of a room, never shown by the console */
#define BLOCK 24
#define PLACE_BYTES 0x5A0

static inline int bwram16(int a) { return bwram[a & 0x1FFF] | bwram[(a + 1) & 0x1FFF] << 8; }
static inline int iram16(int a) { return iram[a & 0x7FF] | iram[(a + 1) & 0x7FF] << 8; }

/* the room as it was when the picture was handed over */
static struct {
    uint8_t blocks[0x2000], tiles[9 * PLACE_BYTES], far_tiles[0x4000];
    int stride, width, height;          /* bytes, pixels, pixels */
    int far_w, far_h;                   /* tiles */
    int x, y, far_x, far_y;             /* scrolling, of layers 1 and 2 */
    int loops;
    int theatre, far_number;
    const uint16_t *beside;             /* scenery; 2 * SIDE blocks per row, left and right */
    int rows;
    const uint16_t *far_beside;         /* the same for layer 2 if it does not repeat; tiles */
    int far_rows;
} room;

/* gen/scenery.bin, made by tools/scenery.py: how many; address of a room (or number of a background), rows,
 * where; blocks or tiles */
#define SIDE 8
#define FAR_SIDE 48
extern const uint32_t scenery_data[];
const uint16_t *find_scenery(uint32_t at, int *rows) {
    uint32_t n = scenery_data[0];
    const uint32_t *entry = scenery_data + 1;
    for (uint32_t i = 0; i < n; i++, entry += 3)
        if (entry[0] == at) {
            *rows = entry[1];
            return (const uint16_t *)((const uint8_t *)(scenery_data + 1 + n * 3) + entry[2]);
        }
    return NULL;
}

static uint16_t room_tile(int tx, int ty) {
    if (room.loops) { int w = room.width / 8; tx %= w; if (tx < 0) tx += w; }
    if (ty < 0 || ty >= room.height / 8) return 0;
    int block;
    if (tx < 0 || tx >= room.width / 8) {
        int column = tx < 0 ? (tx + SIDE * 3) / 3 : SIDE + (tx - room.width / 8) / 3;
        if (!room.beside || ty / 3 >= room.rows || tx < -SIDE * 3 || column >= 2 * SIDE) return 0;
        block = room.beside[ty / 3 * 2 * SIDE + column];
        tx = tx < 0 ? tx + SIDE * 3 : tx - room.width / 8;
    } else {
        int at = ty / 3 * room.stride + tx / 3 * 2;
        if (at >= (int)sizeof room.blocks) return 0;
        block = (room.blocks[at] | room.blocks[at + 1] << 8) & 0x3FF;
    }
    const uint8_t *t = room.tiles + (ty % 3 * 3 + tx % 3) * PLACE_BYTES + block * 2;
    return block * 2 < PLACE_BYTES ? t[0] | t[1] << 8 : 0;
}

/* Beside the stage of the theatre hangs more of its curtain: four columns of straight folds from the top of the game's
 * own one, down to the edge of the stage. Every second tile is upside down, so that they join. The edge of the stage goes
 * on, and so do the spectators, who move only in video memory; 8 columns of them repeat. */
static uint16_t theatre_tile(const ppu_regs_t *r, int tx, int ty) {
    int right = tx >= PIC_W / 8;
    if (ty > 24) return ppu_map_entry(r, 0, tx & 31, ty);
    if (ty == 24) return room_tile(0, ty);
    return room_tile((right ? 31 - tx : tx) & 3, 1) ^ (right ? 0x4000 : 0) ^ (ty & 1 ? 0x8000 : 0);
}

static uint16_t far_tile(int tx, int ty) {
    if (room.far_number == 187) tx &= 31;               /* only the left half is a picture */
    if (room.far_beside && (tx < 0 || tx >= room.far_w) && tx >= -FAR_SIDE && tx < room.far_w + FAR_SIDE) {
        ty %= room.far_h; if (ty < 0) ty += room.far_h;
        return room.far_beside[ty * 2 * FAR_SIDE + (tx < 0 ? tx + FAR_SIDE : tx - room.far_w + FAR_SIDE)];
    }
    tx %= room.far_w; if (tx < 0) tx += room.far_w;
    ty %= room.far_h; if (ty < 0) ty += room.far_h;
    const uint8_t *t = room.far_tiles + (ty * room.far_w + tx) * 2;
    return t[0] | t[1] << 8;
}

/* scrolling is known to 10 bits only: the place next to the middle of the wide picture */
static inline int whole(int near, int low) { return near + ((int)((uint32_t)(low - near) << 22) >> 22); }

/* the status bar has a map of its own, which an interrupt switches to */
static int in_status(void) { return iram16(0x9B) == 0xEA1F && ppu.bgsc[1] == 0x58; }

uint16_t wide_tile(const ppu_regs_t *r, int bg, int x, int y) {
    if (in_status()) {
        int column = whole(0, x) >> 3;
        if (column >= 0 && column < 32) return ppu_map_entry(r, bg, column, y >> 3);
        return bg == 1 ? bar_tile(iram16(0x2EA), column, y >> 3 & 31) : 0x2000;
    }
    int middle = wide_width / 2 - wide_view.at;
    if (bg == 0 && wide_view.in_room) {
        int tx = whole(room.x + middle, x) >> 3, ty = whole(room.y, y) >> 3;
        return room.theatre && (tx < 0 || tx >= PIC_W / 8 || ty > 24) ? theatre_tile(r, tx, ty) : room_tile(tx, ty);
    }
    if (bg == 1 && wide_view.far_room && room.theatre) return 0;        /* dark behind the curtain */
    if (bg == 1 && wide_view.far_room) return far_tile(whole(room.far_x + middle, x) >> 3, whole(room.far_y, y) >> 3);
    return grow_tile(r, bg, x, y);
}

void wide_set_width(int w) {
    if (w == wide_width) return;
    wide_width = w;
    wide_view.at = wide_view.fixed = (w - PIC_W) / 2;
    memset(wide_fb, 0, sizeof wide_fb);
}

/* How many of the tiles in the middle are not those of the map? An ending may still have the map of the last room, which is
 * almost empty where Marx is fought: then so few of its own tiles agree that it is not what is shown. */
static int misfits(int bg) {
    ppu_regs_t r = ppu;                 /* as they will be: the status bar has changed some */
    memcpy(r.bgsc, iram + 0x63, 4);
    int wrong = 0, right = 0, x0 = (bg ? room.far_x : room.x) >> 3, y0 = (bg ? room.far_y : room.y) >> 3;
    for (int y = y0 + 1; y < y0 + 20; y++) for (int x = x0 + 1; x < x0 + 31; x++) {
        int seen = ppu_map_entry(&r, bg, x, y), same = seen == (bg ? far_tile(x, y) : room_tile(x, y));
        wrong += !same;
        right += same && seen & 0x3FF;
    }
    return bwram[0x1390] == 8 && right < wrong ? 19 * 30 : wrong;
}

/* Where the original picture begins in the wide one while the camera is at x. The wide picture ends where the
 * room ends, or has a small room in its middle. */
static int place(int x) {
    int middle = (wide_width - PIC_W) / 2, width = iram16(0x755), left = x - middle, last = width - EDGE - wide_width;
    if (iram16(0x322) >> 15) return middle;
    if (last < EDGE) left = (EDGE + last) / 2;
    else left = left < EDGE ? EDGE : left > last ? last : left;
    int at = x - left;
    return at < 0 ? 0 : at > wide_width - PIC_W ? wide_width - PIC_W : at;
}

/* ---- sprites ----
 * The game's routines put the parts of an object into the list for the console and leave out what it cannot
 * show. Here these parts are noted in addition, and which of the others do not move with the room. */
static struct { int n; far_sprite_t far[MOST_FAR]; uint8_t fixed[128]; } next;
static int on_screen;                   /* the next object is placed relative to the screen */
long wide_lost;                         /* sprites for which there was no room even here */

/* The cliff at the end of Revenge of Meta Knight is made of sprites, up to the edge of the old picture. It goes on
 * with the same pieces, 40 pixels each. */
static void grow_cliff(void) {
    static const struct { int8_t x, y; uint8_t tile, large; } pieces[] = {
        {0, 0, 0xC8, 1}, {16, 0, 0xCA, 1}, {0, -16, 0xAB, 1}, {16, -16, 0xAD, 1}, {32, 8, 0xDC, 0}, {32, 0, 0xCC, 0}, {32, -8, 0xBF, 0}, {32, -16, 0xAF, 0}};
    int last = -1;                      /* the last piece with tile CA */
    for (int i = 0; i < 128; i++) {
        const uint8_t *s = iram + 0xA4 + i * 4;
        if (s[2] == 0xCA && s[3] == 0x38 && s[1] < 0xE0 && (last < 0 || s[0] > iram[0xA4 + last * 4])) last = i;
    }
    if (last < 0) return;
    int x = iram[0xA4 + last * 4] - 16, y = iram[0xA5 + last * 4];
    if (x < 200) return;
    for (int part = 4; x < (wide_width + PIC_W) / 2; x += 40, part = 0)
        for (; part < 8 && wide_nsprites < MOST_FAR; part++)
            wide_sprites[wide_nsprites++] = (far_sprite_t){x + pieces[part].x, y + pieces[part].y, pieces[part].tile, 0x38, pieces[part].large, 127, 0};
}

static void take_sprites(void) {
    wide_nsprites = next.n;
    memcpy(wide_sprites, next.far, next.n * sizeof *next.far);
    memcpy(wide_fixed, next.fixed, sizeof wide_fixed);
    if (bwram16(0x1390) == 8 && iram16(0x2EA) == 4) grow_cliff();
}

void hook_sprites_begin(void) { next.n = 0; memset(next.fixed, 0, sizeof next.fixed); on_screen = 0; }
void hook_on_screen(void) { on_screen = 1; }

static void add_far(int at, far_sprite_t f) {
    if (next.n == MOST_FAR) { wide_lost++; return; }
    memmove(next.far + at + 1, next.far + at, (next.n++ - at) * sizeof f);
    next.far[at] = f;
}

/* which objects were drawn since the last line of the log */
static struct { uint8_t drawn; int16_t x, y; } shown[64];
void wide_log(FILE *f, long frame) {
    fprintf(f, "%ld %d %d %d %d", frame, bwram16(0x1390), wide_width, wide_view.at, iram16(0x2F2) | iram16(0x2EE) << 8 | iram16(0x2EA) << 16);
    for (int i = 0; i < 64; i++) {
        int kind = (int16_t)bwram16(0x23C + i * 2);
        if (kind >= 0) fprintf(f, " %d:%X:%d:%d,%d", i, kind, shown[i].drawn, shown[i].x, shown[i].y);
        shown[i].drawn = 0;
    }
    fputc('\n', f);
}
void hook_no_place(void) { wide_full++; }

/* one object: a list of 5 bytes for each part at A:Y, see $00:ACCE. back: is it added at the end of the list? */
static void object(int back, uint16_t keep, uint16_t set, uint16_t add) {
    int fixed = on_screen;
    on_screen = 0;
    if (wide_width == PIC_W) return;
    int front = iram16(0x21), end = iram16(0x28), i = ((back ? end - 1 : front) - 0x30A4) >> 2;
    int full = back ? end < front : front >= end;
    int x0 = (int16_t)(iram16(0x2F) + iram16(0x5B)), y0 = (int16_t)(iram16(0x31) + iram16(0x5D) - 1);
    uint32_t list = (uint32_t)(sa1.a & 0xFF) << 16 | sa1.y;
    int slot = iram16(0x39) >> 1;
    if (slot < 64) { shown[slot].drawn |= 1 + fixed; shown[slot].x = x0; shown[slot].y = y0; }
    for (int n = 0; n < 128; n++, list += 5) {
        uint8_t flags = sa1_peek(list);
        int x = x0 + (int8_t)sa1_peek(list + 1), y = y0 + (int8_t)sa1_peek(list + 2);
        uint16_t what = (((sa1_peek(list + 3) | sa1_peek(list + 4) << 8) & keep) | set) + add;
        if (y >= -32 && y < 0xE0) {
            int seen = x >= -256 && x < 256;
            if (seen && !full) {
                if (i >= 0 && i < 128) next.fixed[i] = fixed;
                i += back ? -1 : 1;
                front += back ? 0 : 4;
                end -= back ? 4 : 0;
                full = back ? end < front : front >= end;
            } else if (x > -WIDE_MAX && x < WIDE_MAX) {
                int before = back ? i + 1 : i, at = 0;
                far_sprite_t f = {x, y, what, what >> 8, flags & 1, before, fixed};
                while (at < next.n && (back ? next.far[at].before < before : next.far[at].before <= before)) at++;
                add_far(at, f);
            }
        }
        if (flags & 2) break;
    }
}
void hook_object_front(void) { object(0, iram16(2), iram16(4), 0); }
void hook_object_back(void) { object(1, iram16(2), iram16(4), 0); }
void hook_object_added(void) { object(0, 0xFFFF, 0, iram16(0x33)); }
void hook_object_colored(void) { object(0, iram16(0x33), 0, iram16(0x35)); }

/* ---- the edges of the picture, for the game ----
 * It creates enemies when the edge of the picture comes near them, and removes what is far outside. These
 * hooks change the register that is compared, so that it looks to the game as if the wide edges were at 0 and 256.
 * Each may run twice when a state was saved there, so they calculate everything anew. */
static int widened(void) {
    if (wide_width == PIC_W || !iram16(0x753)) return 0;
    int mode = bwram16(0x1390);
    return mode == 3 || mode == 13 || mode == 14;
}
static int left_part(void) { return widened() ? place((int16_t)iram16(0x37)) : 0; }
static int right_part(void) { return widened() ? wide_width - PIC_W - left_part() : 0; }

static int squeeze(int x) {             /* a place relative to the original picture */
    int l = left_part(), r = right_part();
    if (x < 0) return x + l > -1 ? -1 : x + l;
    if (x > 255) return x - r < 255 ? 255 : x - r;
    return x;
}
void hook_outside(void) { sa1.a = squeeze((int16_t)sa1.a); }

/* the same where only 0 to 255 counts as inside, before the camera is subtracted */
void hook_inside(void) {
    int camera = bwram16(0x135E), x = (int16_t)(sa1.a - camera);
    if (x < 0 && x >= -left_part()) x = 0;
    if (x > 255 && x <= 255 + right_part()) x = 255;
    sa1.a = camera + x;
}

/* enemies are looked for between two edges, the old one ($333E) and the new one ($3037) */
static void edge(int camera, int right) {
    camera = (int16_t)camera;
    int at = widened() ? place(camera) : 0;
    sa1.a = right ? camera + 0x120 + (widened() ? wide_width - PIC_W - at : 0) : camera - at - 0x20;
}
void hook_new_left(void) { edge(iram16(0x37), 0); }
void hook_new_right(void) { edge(iram16(0x37), 1); }
void hook_old_left(void) { edge(iram16(0x33E), 0); }
void hook_old_right(void) { edge(iram16(0x33E), 1); }

/* things that are created near the picture: 128 pixels around it */
void hook_near_left(void) { int a = (int16_t)iram16(0x37) - 0x80 - left_part(); sa1.a = a < 0 ? 0 : a; }
void hook_near_right(void) { sa1.a = iram16(0x37) + 0x180 + right_part(); }
/* enemies that turn round when they come to the edge */
void hook_turn_left(void) { sa1.a = iram16(0x37) + 0x0C - left_part(); if (sa1.a & 0x8000) sa1.a = 0; }
void hook_turn_right(void) { sa1.a = iram16(0x37) + 0xF4 + right_part(); }
void hook_seen_right(void) { sa1.a = iram16(0x37) + 0x100 + right_part(); }

void wide_new_picture(void) {
    if (wide_width == PIC_W) return;
    int middle = (wide_width - PIC_W) / 2;
    take_sprites();
    room.stride = iram16(0x753);
    room.width = iram16(0x755);
    room.height = iram16(0x759);
    room.loops = iram16(0x322) >> 15;
    room.far_w = iram16(0x33A);
    room.far_h = iram16(0x33C);
    room.x = (int16_t)iram16(0x4F);
    room.far_x = (int16_t)iram16(0x51);
    room.y = (int16_t)iram16(0x55);
    room.far_y = (int16_t)iram16(0x57);
    memcpy(room.blocks, wram + 0x10000, sizeof room.blocks);
    memcpy(room.tiles, wram + 0x13000, sizeof room.tiles);
    memcpy(room.far_tiles, wram + 0x8000, sizeof room.far_tiles);
    uint32_t address = (uint32_t)(iram16(0x2F8) & 0xFF) << 16 | iram16(0x2F6);
    room.beside = room.far_beside = NULL;
    room.theatre = room.far_number = 0;
    if (iram16(0x2F6) && address >= 0xC00000) {
        room.beside = find_scenery(address, &room.rows);
        room.far_number = rom[rom_offset(address + 0x20)];
        room.theatre = room.far_number == 196 || room.far_number == 197;
        room.far_beside = find_scenery(room.far_number, &room.far_rows);
    }
    int picture = (iram[0x61] & 7) == 1;
    wide_misfits = -1;
    wide_view.in_room = wide_view.far_room = 0;
    if (picture && room.stride && room.width >= PIC_W && bwram[0x1390] != 1) {      /* 1: the board with the games */
        wide_misfits = misfits(0);
        wide_view.in_room = wide_misfits < 19 * 30 / 4;
    }
    if (picture && wide_view.in_room && room.far_w && room.far_h && room.far_w * room.far_h * 2 <= (int)sizeof room.far_tiles)
        wide_view.far_room = misfits(1) < 19 * 30 / 4;
    /* a frame stays in the middle, whatever room is seen in it */
    ppu_regs_t r = ppu;                 /* as they will be */
    memcpy(r.bgsc, iram + 0x63, 4);
    r.tm = iram[0x72];
    for (int bg = 0; bg < 3; bg++) { r.hofs[bg] = iram16(0x4F + 2 * bg); r.vofs[bg] = iram16(0x55 + 2 * bg); }
    wide_view.at = wide_view.in_room && !grow_framed(&r) ? place((int16_t)iram16(0x37)) : middle;
    /* what has its place on the screen goes to the middle, but stays with a framed picture that is a little beside it */
    wide_view.fixed = abs(wide_view.at - middle) <= 16 ? wide_view.at : middle;
}

static void check_middle(int row, int at) {
    const uint32_t *a = framebuffer + row * PIC_W, *b = wide_fb + row * wide_width + at;
    int differ = 0, excused = 0;
    for (int x = 4; x < PIC_W - 4; x++) differ += a[x] != b[x];      /* the game hides the edges */
    if (!differ) return;
    for (int i = 0; i < wide_nsprites && !excused; i++) {
        const far_sprite_t *f = &wide_sprites[i];
        excused = f->x > -64 && f->x < PIC_W + 64 && ((row - f->y) & 255) < 64;
    }
    if (at != wide_view.fixed) for (int i = 0; i < 128 && !excused; i++) excused = wide_fixed[i] && ((row - oam[i * 4 + 1]) & 255) < 64;
    if (excused) wide_excused += differ; else wide_differ += differ;
}

void wide_line(int row) {
    if (wide_width == PIC_W || wide_unseen) return;
    if (row == 0) grow_frame();
    int at = in_status() ? (wide_width - PIC_W) / 2 : wide_view.at;
    ppu_render(row, -at, wide_width - at, wide_fb + row * wide_width);
    if (counting_sprites) check_middle(row, at);
}

void wide_loaded(void) {
    hook_sprites_begin();
    wide_new_picture();
}
