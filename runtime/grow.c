/* What is beside a layer that does not come from the map of a room: menus, titles, maps, endings, bosses.
 *
 * A layer is a map of 32 or 64 columns that the console repeats on all sides, and only 32 are on the screen. Each
 * band of rows (they are separated by even rows) is continued on its own:
 *
 *   - a small pattern repeats;
 *   - so does what scrolls, unless it is a thing on empty ground, such as a card that slides in: that stays one;
 *   - where the last columns are empty or equal, or two take turns, they go on;
 *   - if the map goes on beside the screen, or its ends fit together, that is shown;
 *   - everything else grows: the picture itself tells which tiles stand beside and on top of each other, and each new
 *     column is the one that fits best to the two before it. If it knows too little for that, its edge is mirrored.
 */
#include <string.h>
#include "snes.h"
#include "wide.h"

#define ROWS 30
#define COLS 32
#define SIDE 44                 /* new columns on each side; in a room the picture need not be in the middle */
#define CHOICES 24
#define LAYERS 12
#define STILL 64                        /* pictures without scrolling */

typedef struct {
    int bg, bgsc, bgmode, used, moved, h;       /* used, moved: in which picture for the last time */
    int x, y;                           /* where the screen begins, in tiles */
    uint32_t hash;
    uint16_t side[ROWS][2 * SIDE];      /* left, right */
} layer_t;
static layer_t layers[LAYERS];
static int now = STILL + 1;

typedef uint16_t grid_t[ROWS][COLS];

void grow_frame(void) { now++; }

/* ---- fitting columns ---- */
#define IDS 1024
static uint16_t ids[IDS], id_of[0x10000];
static uint8_t above[IDS][IDS];
static int nids;

static float price(int n) { return n ? 4.0f / (n + 1.5f) : 9; }

/* returns how often nothing was known */
static int grow_side(const grid_t g, int y0, int y1, int right, uint16_t out[ROWS][2 * SIDE]) {
    uint16_t near[ROWS], far[ROWS], common[ROWS];
    int step = right ? 1 : -1, edge = right ? COLS - 1 : 0, unknown = 0;
    for (int y = y0; y < y1; y++) {
        int most = 0;
        near[y] = g[y][edge];
        far[y] = g[y][edge - step];
        for (int x = 0; x < COLS; x++) {
            int n = 0;
            for (int k = 0; k < COLS; k++) n += g[y][k] == g[y][x];
            if (n > most) { most = n; common[y] = g[y][x]; }
        }
    }
    for (int n = 0; n < SIDE; n++) {
        uint16_t id[ROWS][CHOICES];
        uint8_t from[ROWS][CHOICES];
        float cost[ROWS][CHOICES];
        int choices[ROWS];
        for (int y = y0; y < y1; y++) {
            int k = 0, once[CHOICES] = {0}, twice[CHOICES] = {0};
            for (int v = y0; v < y1; v++)
                for (int x = right ? 0 : 1; x < (right ? COLS - 1 : COLS); x++) {
                    if (g[v][x] != near[y]) continue;
                    uint16_t b = g[v][x + step];
                    int i = 0;
                    while (i < k && id[y][i] != b) i++;
                    if (i == k) { if (k == CHOICES) continue; id[y][k++] = b; }
                    once[i]++;
                    if (x - step >= 0 && x - step < COLS && g[v][x - step] == far[y]) twice[i] += 1 + (v == y);
                }
            if (!k) {
                unknown += n < 24;
                id[y][k++] = near[y];
                if (common[y] != near[y]) id[y][k++] = common[y];
            }
            choices[y] = k;
            for (int i = 0; i < k; i++) {
                float c = twice[i] ? 1.5f * price(twice[i]) : 3 + price(once[i]), best = 0;
                from[y][i] = 0;
                if (y > y0) {
                    best = 1e9f;
                    for (int j = 0; j < choices[y - 1]; j++) {
                        int seen = above[id_of[id[y - 1][j]]][id_of[id[y][i]]];
                        float t = cost[y - 1][j] + (seen ? 2.0f / (seen + 1) : 10);
                        if (t < best) { best = t; from[y][i] = j; }
                    }
                }
                cost[y][i] = best + c;
            }
        }
        int i = 0;
        for (int k = 1; k < choices[y1 - 1]; k++) if (cost[y1 - 1][k] < cost[y1 - 1][i]) i = k;
        for (int y = y1 - 1; y >= y0; y--) {
            out[y][right ? SIDE + n : SIDE - 1 - n] = id[y][i];
            i = from[y][i];
        }
        for (int y = y0; y < y1; y++) { far[y] = near[y]; near[y] = out[y][right ? SIDE + n : SIDE - 1 - n]; }
    }
    return unknown;
}

static void learn(const grid_t g, int forget) {
    if (!forget) nids = 0;
    for (int y = 0; y < ROWS; y++)
        for (int x = 0; x < COLS; x++) {
            uint16_t t = g[y][x];
            if (!forget && (id_of[t] >= nids || ids[id_of[t]] != t)) { id_of[t] = nids; ids[nids++] = t; }
            if (!y) continue;
            uint8_t *n = &above[id_of[g[y - 1][x]]][id_of[t]];
            *n = forget ? 0 : *n + (*n < 255);
        }
}

/* ---- what kind of thing is it? ---- */
typedef struct { uint8_t left[8], right[8]; int16_t even; } tile_t;  /* the colours at both ends; its only colour, or -1 */
static tile_t looks[IDS];

/* bits of a color */
static int bits_of(const ppu_regs_t *r, int bg) {
    static const uint8_t bits[8][2] = {{2, 2}, {4, 4}, {4, 4}, {8, 4}, {8, 2}, {4, 2}, {4, 2}, {8, 8}};
    return bg < 2 ? bits[r->bgmode & 7][bg] : 2;
}

static void look_of(const ppu_regs_t *r, int bg, uint16_t e, tile_t *t) {
    int bits = bits_of(r, bg), base = (r->bgnba[bg >> 1] >> (bg & 1) * 4 & 15) << 12;
    int all = -1;
    t->even = 0;
    for (int y = 0; y < 8; y++) {
        int a = base + (e & 0x3FF) * bits * 4 + (e & 0x8000 ? 7 - y : y), first = 0, last = 0;
        for (int p = 0; p < bits; p++) {
            int b = vram[(a + (p >> 1) * 8) & 0x7FFF] >> (p & 1) * 8 & 0xFF;
            if (b && b != 0xFF) t->even = -1;
            first |= (b >> 7) << p;
            last |= (b & 1) << p;
        }
        if (e & 0x4000) { int k = first; first = last; last = k; }
        if (all >= 0 && all != first) t->even = -1;
        all = first;
        t->left[y] = first ? first | (e >> 6 & 0x70) : 0;
        t->right[y] = last ? last | (e >> 6 & 0x70) : 0;
    }
    if (!t->even) t->even = t->left[0];
}
static const tile_t *looks_like(const ppu_regs_t *r, int bg, uint16_t e) {
    static tile_t other;
    if (id_of[e] < nids && ids[id_of[e]] == e) return &looks[id_of[e]];
    look_of(r, bg, e, &other);
    return &other;
}

static int same_columns(const grid_t g, int y0, int y1, int a, int b) {
    for (int y = y0; y < y1; y++) if (g[y][a] != g[y][b]) return 0;
    return 1;
}

/* the width of a pattern that fills these rows, or 0 */
static int period(const grid_t g, int y0, int y1) {
    for (int p = 1; p <= 8; p++) {
        int x = 0;
        while (x + p < COLS && same_columns(g, y0, y1, x, x + p)) x++;
        if (x + p == COLS) return p;
    }
    return 0;
}

/* column x of the map, counted from the left edge of the screen */
static uint16_t entry(const ppu_regs_t *r, const layer_t *l, int x, int y) { return ppu_map_entry(r, l->bg, l->x + x, l->y + y); }

static int same_map_columns(const ppu_regs_t *r, const layer_t *l, int y0, int y1, int a, int b) {
    for (int y = y0; y < y1; y++) if (entry(r, l, a, y) != entry(r, l, b, y)) return 0;
    return 1;
}

/* has the whole column one colour? */
static int even_column(const ppu_regs_t *r, const layer_t *l, int y0, int y1, int x) {
    int color = looks_like(r, l->bg, entry(r, l, x, y0))->even;
    for (int y = y0 + 1; y < y1 && color >= 0; y++) if (looks_like(r, l->bg, entry(r, l, x, y))->even != color) return 0;
    return color >= 0;
}

/* how much of the edge between two columns does not match? */
static float seam(const ppu_regs_t *r, const layer_t *l, int y0, int y1, int a, int b) {
    int bad = 0;
    for (int y = y0; y < y1; y++) {
        tile_t t = *looks_like(r, l->bg, entry(r, l, a, y));
        const tile_t *u = looks_like(r, l->bg, entry(r, l, b, y));
        for (int k = 0; k < 8; k++) bad += t.right[k] != u->left[k];
    }
    return bad / (8.0f * (y1 - y0));
}

/* Does the map go on beside the screen? It may also be cut there, or hold something else. */
static int goes_on(const ppu_regs_t *r, const layer_t *l, int y0, int y1, int right) {
    float inside = 0, beside = 0;
    for (int x = 0; x + 1 < COLS; x++) inside += seam(r, l, y0, y1, x, x + 1) / (COLS - 1);
    if (seam(r, l, y0, y1, right ? COLS - 1 : -1, right ? COLS : 0) > inside * 1.4f + .02f) return 0;
    if (!(r->bgsc[l->bg] & 1)) return 1;
    for (int n = 0; n < 23; n++) beside += seam(r, l, y0, y1, right ? COLS + n : -2 - n, right ? COLS + n + 1 : -1 - n) / 23;
    return beside <= inside * 1.4f + .02f;
}

/* A painting that does not repeat: a strip at its edge is seen in mirrors, back and forth. */
static void mirror(layer_t *l, const grid_t g, int y0, int y1, int right, int strip) {
    for (int y = y0; y < y1; y++)
        for (int n = 0; n < SIDE; n++) {
            int k = n % (2 * strip), back = k >= strip;
            if (back) k = 2 * strip - 1 - k;
            l->side[y][right ? SIDE + n : SIDE - 1 - n] = g[y][right ? COLS - 1 - k : k] ^ (back ? 0 : 0x4000);
        }
}
#define STRIP 8

/* a painting: hardly any tile stands twice in a column */
static int painted(const grid_t g, int y0, int y1) {
    int n = 0;
    if (y1 - y0 < ROWS / 2) return 0;
    for (int x = 0; x < COLS; x++)
        for (int y = y0; y < y1; y++) {
            int v = y0;
            while (v < y && g[v][x] != g[y][x]) v++;
            n += v == y;
        }
    return n * 10 > (y1 - y0) * COLS * 8;
}

/* ---- walls behind framed text, made by tools/walls.py ---- */
#define WALL_ROWS 32
#define WALL_COLS (2 * SIDE + COLS)
#define FRAME 3                         /* columns of the wall beside the frame */

/* Is a map such a wall, where the screen begins at tile x, y? It may stand some rows higher or lower than in the ROM,
 * and have other colours. Returns its tiles, and in dy how many rows lower the row 0 of the map is. */
static const uint16_t *find_wall(const ppu_regs_t *r, int bg, int x, int y, int *dy) {
    static const uint32_t walls[] = {0xE85314, 0xE8B104, 0xE8B6B8, 0xE9E84F, 0xEA4DE4};
    for (size_t i = 0; i < sizeof walls / sizeof *walls; i++) {
        int rows;
        const uint16_t *w = find_scenery(walls[i], &rows);
        for (*dy = 0; w && *dy <= 1; ++*dy) {
            int same = 0, all = 0;
            for (int v = 0; v < 26; v++)
                for (int u = 0; u < 2 * FRAME; u++, all++) {
                    int tx = (u < FRAME ? u : COLS - 2 * FRAME + u), ty = (y + v) & 31;
                    if (ty + *dy >= WALL_ROWS) continue;
                    same += !((ppu_map_entry(r, bg, tx, ty) ^ w[(ty + *dy) * WALL_COLS + SIDE + tx]) & 0xC3FF);
                }
            if (same * 10 >= all * 9 && !(x & 31)) return w;
        }
    }
    return NULL;
}

static int wall(const ppu_regs_t *r, layer_t *l) {
    int dy, other = 0;
    const uint16_t *w = find_wall(r, l->bg, l->x, l->y, &dy);
    if (!w) return 0;
    /* its colours: those of the map if that has only one kind */
    uint16_t first = ppu_map_entry(r, l->bg, 0, 1) & 0x3C00;
    for (int y = 0; y < 20; y++) for (int x = 0; x < FRAME; x++) other |= (ppu_map_entry(r, l->bg, x, y) & 0x3C00) != first;
    for (int y = 0; y < ROWS; y++)
        for (int n = 0; n < 2 * SIDE; n++) {
            uint16_t e = w[(((l->y + y) & 31) + dy) % WALL_ROWS * WALL_COLS + (n < SIDE ? n : n + COLS)];
            l->side[y][n] = other ? e : (e & 0xC3FF) | first;
        }
    return 1;
}

int grow_framed(const ppu_regs_t *r) {
    int dy;
    for (int bg = 0; bg < 3; bg++)
        if ((r->tm >> bg & 1) && !(r->bgsc[bg] & 3) && find_wall(r, bg, r->hofs[bg] >> 3, r->vofs[bg] >> 3, &dy)) return 1;
    return 0;
}

/* The chequered flag at the start of Gourmet Race is made of tilted squares, which are the same 4 columns and 8 rows
 * farther, and 6 columns and 2 rows farther. Slanting rows of them go: the white ones from the left to the right, then
 * the blue ones from the right to the left. Beside the picture each does what it does inside; those which are
 * farther out are like the last one that is seen. */
#define FLAG_ROWS 23
enum { NOTHING, BLUE, WHITE };          /* tiles; the others are edges between two of these */
static const uint16_t flag_whole[10][8] = {     /* by the place across the slanting rows, and the row */
    {0xE009, 0, 0xE009, 0, 0x200A, 0, 0x200A, 0},
    {0, 0xE00A, 0, 0x2009, 0, 0x2009, 0, 0xE00A},
    {0x2002, 0, 0xE004, 0, 0x2001, 0, 0x2003, 0},
    {0, 0x2002, 0, 0x2001, 0, 0x2001, 0, 0x2002},
    {0x2002, 0, 0xE003, 0, 0x2001, 0, 0x2004, 0},
    {0, 0x2002, 0, 0x2001, 0, 0x2001, 0, 0x2002},
    {0x2002, 0, 0x2001, 0, 0x2001, 0, 0x2002, 0},
    {0, 0xE004, 0, 0x2001, 0, 0x2003, 0, 0x2002},
    {0x2002, 0, 0x2001, 0, 0x2001, 0, 0x2002, 0},
    {0, 0xE003, 0, 0x2001, 0, 0x2004, 0, 0x2002}};
static int across(int x, int y, const uint16_t **whole) {
    int a = 2 * x - y, k = (a + 1000) / 10 - 100;
    *whole = &flag_whole[a - 10 * k][(y - 2 * k) & 7];
    return a;
}
enum { FIRST = 30, ROWS_OF_SQUARES = 60 };
typedef struct { int first[3], last[3]; uint8_t there[3][ROWS_OF_SQUARES]; } flag_t;     /* by colour */
static uint16_t flag_tile(const flag_t *f, int x, int y) {
    static const uint8_t no_white[] = {0, 1, 0, 7, 8, 5, 6, 7, 8, 13, 14, 11, 12, 13, 14}, no_blue[] = {0, 0, 2, 6, 5, 5, 6, 0, 0, 12, 11, 11, 12, 0, 0};
    const uint16_t *w;
    int gone[3], turned = 0;
    for (int colour = BLUE; colour <= WHITE; colour++) {
        int a = across(x, y, &w) + 10 * FIRST, k = a / 10;
        if ((*w & 0x3FF) > WHITE && a % 10 < 2) {       /* an edge between two rows */
            across(x - 1, y, &w);
            int before = *w & 0x3FF;
            across(x + 1, y, &w);
            if (before == colour || (before > WHITE && (*w & 0x3FF) != colour)) k--;
        }
        k = k < f->first[colour] ? f->first[colour] : k > f->last[colour] ? f->last[colour] : k;
        gone[colour] = !f->there[colour][k];
    }
    across(x, y, &w);
    int tile = *w & 0x3FF;
    if (gone[WHITE]) tile = no_white[tile];
    if (gone[BLUE]) {
        turned = tile > WHITE ? 0xC000 : 0;
        tile = no_blue[tile];
    }
    return tile ? tile | ((*w & 0xFC00) ^ turned) : 0;
}
static int flag(const ppu_regs_t *r, layer_t *l, const grid_t g) {
    const uint16_t *w;
    flag_t seen = {{0, ROWS_OF_SQUARES, ROWS_OF_SQUARES}, {0}, {{0}}};
    if (bwram[0x1390] != 3 || iram[0x2EA] != 2 || l->bg != 2 || r->bgsc[2] != 0x50 || l->y || l->x) return 0;
    for (int y = 0; y < FLAG_ROWS; y++)
        for (int x = 0; x < COLS; x++) if ((g[y][x] & 0x3FF) > 14) return 0;
    for (int y = 0; y < FLAG_ROWS; y++)
        for (int x = 0; x < COLS; x++) {
            int k = (across(x, y, &w) + 10 * FIRST) / 10, tile = *w & 0x3FF;
            if (tile > WHITE) continue;
            seen.there[tile][k] = (g[y][x] & 0x3FF) == tile;
            if (k < seen.first[tile]) seen.first[tile] = k;
            if (k > seen.last[tile]) seen.last[tile] = k;
        }
    int same = 0, any = 0;
    for (int y = 0; y < FLAG_ROWS; y++)
        for (int x = 0; x < COLS; x++) {
            same += flag_tile(&seen, x, y) == (g[y][x] & 0x3FF ? g[y][x] : 0);
            any |= g[y][x] & 0x3FF;
        }
    if (!any || same * 10 < FLAG_ROWS * COLS * 9) return 0;             /* something else, or it is gone */
    for (int y = 0; y < ROWS; y++)
        for (int n = 0; n < 2 * SIDE; n++)
            l->side[y][n] = y < FLAG_ROWS ? flag_tile(&seen, n < SIDE ? n - SIDE : n - SIDE + COLS, y) : g[y][n < SIDE ? 0 : COLS - 1];
    return 1;
}

/* Pictures with the same few figures in many places. from: where on the screen each of them is whole; at: where in the
 * picture, which begins at 0, it is put. Megaton Punch's was made to repeat with an offset, but the console cannot do that. */
#define MOST_AT 40
typedef struct {
    uint8_t mode, bg, map;
    uint16_t first;                     /* the first tile of the map */
    uint8_t plain_x, plain_y;           /* where nothing is */
    struct { uint8_t x, y, w, h; } from[5];
    int8_t step_x, step_y, times;
    struct { uint8_t what; int8_t x, y; } at[MOST_AT];
} figures_t;
static const figures_t figures[] = {
    {11, 1, 0x58, 0x16, 3, 0, {{5, 7, 10, 9}}, 31, 3, 2,                                                    /* Megaton Punch */
        {{0, -6, 0}, {0, 12, -4}, {0, 25, 3}, {0, 5, 7}, {0, 21, 15}, {0, 0, 19}, {0, 13, 23}}},
    {4, 0, 0x4A, 0xFFFF, 0, 0, {{10, 0, 3, 3}, {18, 22, 3, 3}, {4, 0, 4, 4}, {1, 1, 3, 3}}, 0, 0, 0,         /* game over */
        {{1, -1, 8}, {0, -5, 2}, {3, -10, 0}, {2, -16, 3}, {1, -22, 1}, {0, -7, 8}, {3, -13, 9}, {1, -19, 10}, {2, -6, 13},
         {0, -11, 15}, {1, -17, 16}, {3, -22, 17}, {1, -5, 20}, {3, -10, 21}, {0, -15, 22}, {2, -21, 23}, {0, -7, 25},
         {2, 29, 2}, {3, 30, 7}, {1, 30, 19}, {0, 36, 1}, {2, 41, 3}, {3, 47, 0}, {1, 51, 4}, {1, 35, 7}, {3, 40, 9}, {0, 45, 8},
         {2, 50, 11}, {1, 34, 13}, {3, 39, 15}, {1, 44, 14}, {0, 49, 18}, {2, 36, 19}, {3, 43, 21}, {1, 48, 23}, {0, 53, 22},
         {0, 35, 25}, {2, 40, 25}}},
};
static int scattered(const ppu_regs_t *r, layer_t *l, const grid_t g) {
    for (size_t i = 0; i < sizeof figures / sizeof *figures; i++) {
        const figures_t *f = &figures[i];
        if (f->mode != bwram[0x1390] || f->bg != l->bg || f->map != r->bgsc[l->bg] || l->x || l->y) continue;
        if (f->first != 0xFFFF && (g[0][0] & 0x3FF) != f->first) continue;
        uint16_t plain = g[f->plain_y][f->plain_x];
        for (int y = 0; y < ROWS; y++) for (int n = 0; n < 2 * SIDE; n++) l->side[y][n] = plain;
        for (int again = -f->times; again <= f->times; again++)
            for (int k = 0; k < MOST_AT && (f->at[k].x || f->at[k].y); k++) {
                int what = f->at[k].what, x0 = f->at[k].x + again * f->step_x, y0 = f->at[k].y + again * f->step_y;
                for (int v = 0; v < f->from[what].h; v++)
                    for (int u = 0; u < f->from[what].w; u++) {
                        int x = x0 + u, y = y0 + v;
                        uint16_t e = g[f->from[what].y + v][f->from[what].x + u];
                        if (y < 0 || y >= ROWS || x < -SIDE || x >= COLS + SIDE || (x >= 0 && x < COLS) || !((e ^ plain) & 0x3FF)) continue;
                        l->side[y][x < 0 ? x + SIDE : x - COLS + SIDE] = e;
                    }
            }
        return 1;
    }
    return 0;
}

/* The end of The Arena and of Milky Way Wishes: a wall with stars and a window in its middle. Both halves of the wall
 * fit together where the picture ends, and without the 16 columns of the window in the middle, too. */
static int starry_wall(const ppu_regs_t *r, layer_t *l, const grid_t g) {
    if (bwram[0x1390] != 8 || (iram[0x2EA] != 6 && iram[0x2EA] != 5) || l->bg != 1 || r->bgsc[1] != 0x28 || l->x || l->y) return 0;
    uint16_t plain = g[11][3];
    for (int y = 0; y < ROWS; y++)
        for (int n = 0; n < 2 * SIDE; n++) {
            int x = (n - SIDE) & 15, from = x < 8 ? x : x + 16;
            uint16_t e = g[y][from];
            if (y > 4 && y < 29) {
                if (x == 7 || x == 8 || (y > 17 && x < 8) || (y > 23 && x < 11)) e = plain;           /* window, and a star cut by it */
                if (y > 5 && y < 15 && x > 8 && x < (y < 8 ? 13 : 14)) e = plain;     /* another one */
                if (y == 6 && x == 12) e = g[5][27];
            }
            l->side[y][n] = e;
        }
    return 1;
}

/* Clouds on an even sky: those that the edge of the map cuts are completed like others of the same kind, or in a mirror,
 * and all come again 32 columns away where there is room. This uses the whole map, so nothing changes while it scrolls. */
#define SKY_COLS (COLS + 2 * SIDE)
#define MOST_CLOUDS 96
#define MOST_TILES 2048
static int clouds(const ppu_regs_t *r, layer_t *l) {
    static uint16_t sky[64][SKY_COLS];
    static uint8_t used[64][SKY_COLS], group[64][COLS], empty[64][COLS];
    static struct { int n, cut; struct { int16_t y, x; uint16_t e; } at[MOST_TILES]; } cloud[MOST_CLOUDS];
    static uint32_t done;
    if (bwram[0x1390] != 8 || iram[0x2EA] != 0 || l->bg != 1 || (r->bgsc[1] != 0x50 && r->bgsc[1] != 0x52) || l->x) return 0;
    if (r->bgsc[1] == 0x50 && ppu_map_entry(r, 1, 0, 0) != 0x3C1E) return 0;            /* the sunset */
    int rows = r->bgsc[1] & 2 ? 64 : 32, n = 0;
    uint32_t hash = r->bgsc[1] ^ l->hash;       /* with the graphics, which may come later */
    for (int y = 0; y < rows; y++) for (int x = 0; x < COLS; x++) hash = (hash ^ ppu_map_entry(r, 1, x, y)) * 16777619u;
    if (hash != done) {
        done = hash;
        for (int y = 0; y < rows; y++) {
            uint16_t plain = 0;
            for (int x = COLS - 1; x >= 0; x--) {
                uint16_t e = ppu_map_entry(r, 1, x, y);
                tile_t t;
                look_of(r, 1, e, &t);
                empty[y][x] = t.even >= 0;
                if (empty[y][x]) plain = e;
            }
            for (int x = 0; x < SKY_COLS; x++) { sky[y][x] = plain; used[y][x] = 0; }
        }
        memset(group, 0, sizeof group);
        for (int y = 0; y < rows; y++)
            for (int x = 0; x < COLS; x++) {
                if (empty[y][x] || group[y][x] || n == MOST_CLOUDS) continue;
                cloud[n].n = 1; cloud[n].cut = 0;
                cloud[n].at[0].y = y; cloud[n].at[0].x = x;
                group[y][x] = n + 1;
                for (int i = 0; i < cloud[n].n; i++) {
                    int v = cloud[n].at[i].y, u = cloud[n].at[i].x;
                    cloud[n].at[i].e = ppu_map_entry(r, 1, u, v);
                    cloud[n].cut |= u == 0 ? 1 : u == COLS - 1 ? 2 : 0;
                    for (int k = 0; k < 9; k++) {
                        int b = u + k % 3 - 1, a = v + k / 3 - 1;
                        if (a < 0 || a >= rows || b < 0 || b >= COLS || empty[a][b] || group[a][b] || cloud[n].n == MOST_TILES) continue;
                        group[a][b] = n + 1;
                        cloud[n].at[cloud[n].n].y = a; cloud[n].at[cloud[n].n++].x = b;
                    }
                }
                n++;
            }
        for (int i = 0; i < n; i++) {                   /* complete the cut ones */
            if (!cloud[i].cut) continue;
            int whole = -1, dy = 0, dx = 0, own = cloud[i].n;
            for (int k = 0; k < n && whole < 0; k++) {
                if (cloud[k].cut || cloud[k].n < own) continue;
                for (int q = 0; q < cloud[k].n && whole < 0; q++) {
                    if (cloud[k].at[q].e != cloud[i].at[0].e) continue;
                    int a = cloud[i].at[0].y - cloud[k].at[q].y, b = cloud[i].at[0].x - cloud[k].at[q].x, same = 0, wrong = 0;
                    for (int j = 0; j < cloud[k].n; j++) {
                        int y = cloud[k].at[j].y + a, x = cloud[k].at[j].x + b;
                        if (x < 0 || x >= COLS || y < 0 || y >= rows) continue;
                        if (ppu_map_entry(r, 1, x, y) == cloud[k].at[j].e) same++; else wrong++;
                    }
                    if (same == own && !wrong) { whole = k; dy = a; dx = b; }
                }
            }
            for (int j = 0; j < (whole < 0 ? own : cloud[whole].n) && cloud[i].n < MOST_TILES; j++) {
                int y, x;
                uint16_t e;
                if (whole < 0) {
                    y = cloud[i].at[j].y; e = cloud[i].at[j].e ^ 0x4000;
                    x = cloud[i].cut & 1 ? -1 - cloud[i].at[j].x : 2 * COLS - 1 - cloud[i].at[j].x;
                } else { y = cloud[whole].at[j].y + dy; x = cloud[whole].at[j].x + dx; e = cloud[whole].at[j].e; }
                if ((x >= 0 && x < COLS) || y < 0 || y >= rows) continue;
                cloud[i].at[cloud[i].n].y = y; cloud[i].at[cloud[i].n].x = x; cloud[i].at[cloud[i].n++].e = e;
            }
        }
        for (int again = 0; again < 3; again++)         /* where they are, then on both sides */
            for (int i = 0; i < n; i++) {
                int shift = again == 0 ? 0 : again == 1 ? COLS : -COLS, room = 1;
                for (int j = 0; j < cloud[i].n && room && again; j++)
                    for (int k = 0; k < 9; k++) {
                        int x = cloud[i].at[j].x + shift + SIDE + k % 3 - 1, y = cloud[i].at[j].y + k / 3 - 1;
                        if (x < 0 || x >= SKY_COLS || y < 0 || y >= rows) continue;
                        if (used[y][x] || (x >= SIDE && x < SIDE + COLS && k == 4)) room = 0;
                    }
                for (int j = 0; j < cloud[i].n && room; j++) {
                    int x = cloud[i].at[j].x + shift + SIDE, y = cloud[i].at[j].y;
                    if (x < 0 || x >= SKY_COLS) continue;
                    sky[y][x] = cloud[i].at[j].e;
                    used[y][x] = 1;
                }
            }
    }
    for (int y = 0; y < ROWS; y++)
        for (int k = 0; k < 2 * SIDE; k++) l->side[y][k] = sky[(l->y + y) & (rows - 1)][k < SIDE ? k : k + COLS];
    return 1;
}

/* The list of treasures: a heap on both sides, and above it boards that must not come again */
static int treasures(const ppu_regs_t *r, layer_t *l, const grid_t g) {
    if (l->bg || r->bgsc[0] != 0x3C || (g[9][0] & 0x3FF) != 0x124 || (g[0][0] & 0x3FF) != 0x117 || l->x || l->y) return 0;
    for (int y = 0; y < ROWS; y++)
        for (int n = 0; n < 2 * SIDE; n++) {
            int k = (n < SIDE ? SIDE - 1 - n : n - SIDE) & 7, back = k > 3, x = back ? 7 - k : k;       /* 4 columns in mirrors */
            l->side[y][n] = y < 8 ? g[0][0] : g[y][n < SIDE ? x : COLS - 1 - x] ^ (back ? 0 : 0x4000);
        }
    return 1;
}

/* What the rules below would get wrong. map0: map of the first layer, 0 is any; first: the map's first tile, 0 is any */
enum { REPEATS, FROM_LEFT = 32, FROM_RIGHT = 64, AROUND = 96, ONLY_RIGHT = 128 };
static const struct { int8_t mode, game, bg; uint8_t map, map0; uint16_t first; uint8_t how; } special[] = {
    {3, -1, 0, 0x3C, 0, 0, AROUND + 3}, {2, -1, 0, 0x3C, 0, 0, AROUND + 3},     /* frames around text, if they are not such a wall */
    {5, 2, 1, 0x48, 0, 0, REPEATS}, {5, 5, 1, 0x5A, 0, 0, REPEATS},     /* titles of Gourmet Race and Milky Way Wishes */
    {6, 1, 2, 0x58, 0, 0, 2}, {6, 4, 2, 0x58, 0, 0, 2},                 /* the wall around the maps */
    {8, 0, 1, 0x50, 0, 0, FROM_RIGHT + 14},                             /* sunset at the end of Spring Breeze */
    {8, 1, 0, 0x48, 0, 0, ONLY_RIGHT + 2}, {8, 1, 0, 0x48, 0, 0, 8},                                 /* end of Dyna Blade */
    {8, 6, 1, 0x2A, 0, 0, 6}, {8, 6, 0, 0x22, 0, 0, 6}, {8, 5, 1, 0x2A, 0, 0, 6}, {8, 5, 0, 0x22, 0, 0, 6},   /* end of The Arena and of Milky Way Wishes */
    {11, 8, 1, 0x4C, 0, 0, FROM_LEFT + 6}, {11, 8, 0, 0x48, 0, 0, FROM_LEFT + 6},                       /* Megaton Punch */
    {11, 8, 0, 0x54, 0, 0x0801, FROM_LEFT + 2}, {11, 8, 1, 0x58, 0x54, 0x1400, FROM_LEFT + 5},
    {11, 8, 1, 0x58, 0x54, 0, REPEATS},
    {11, 8, 1, 0x58, 0x51, 0x0D26, 8}, {11, 8, 1, 0x58, 0x51, 0, FROM_LEFT + 10},                          /* Samurai Kirby */
};
/* the columns of a map that continue it on one side, by one of these ways: a strip of n columns at the edge is seen in
 * mirrors. It may be the strip of the other edge, on the right (FROM_LEFT) or on the left (FROM_RIGHT), or both strips
 * together on both sides (AROUND). */
static void continue_by(layer_t *l, const grid_t g, int y0, int y1, int right, int how) {
    int strip = how & 31;
    if (how >= AROUND && l->x & 31) how = REPEATS;      /* it slides in */
    int other = how >= AROUND || (right ? how >= FROM_LEFT && how < FROM_RIGHT : how >= FROM_RIGHT);
    if (how && !other) { mirror(l, g, y0, y1, right, strip); return; }
    for (int n = 0; n < SIDE; n++) {
        int x = right ? COLS + n : -1 - n, back = 0;
        if (how) {
            /* k: how far from the edge of the strip where it starts */
            int width = how >= AROUND ? 2 * strip : strip, k = (n + (how >= AROUND ? strip : 0)) % (2 * width);
            back = k >= width;
            if (back) k = 2 * width - 1 - k;
            if (how >= AROUND) k -= strip;              /* 0 is the first column beyond the edge */
            x = right ? COLS + k : -1 - k;
        }
        for (int y = y0; y < y1; y++) l->side[y][right ? SIDE + n : SIDE - 1 - n] = g[y][x & (COLS - 1)] ^ (back ? 0x4000 : 0);
    }
}

static void band(const ppu_regs_t *r, layer_t *l, const grid_t g, int y0, int y1) {
    int p = period(g, y0, y1), moves = now - l->moved < STILL;
    if (p) {
        for (int y = y0; y < y1; y++)
            for (int n = 0; n < SIDE; n++) {
                l->side[y][n] = g[y][((n - SIDE) % p + p) % p];
                l->side[y][SIDE + n] = g[y][(COLS + n) % p];
            }
        return;
    }
    for (int right = 0; right < 2; right++) {
        uint16_t (*out)[2 * SIDE] = l->side;
        int edge = right ? COLS - 1 : 0, step = right ? 1 : -1;
        int how = -1;
        for (int i = sizeof special / sizeof *special - 1; i >= 0; i--)
            if (special[i].mode == bwram[0x1390] && (special[i].game < 0 || special[i].game == iram[0x2EA]) && special[i].bg == l->bg && special[i].map == l->bgsc &&
                (!special[i].map0 || special[i].map0 == r->bgsc[0]) && (!special[i].first || special[i].first == ppu_map_entry(r, l->bg, 0, 0))) how = i;
        if (how >= 0 && special[how].how >= ONLY_RIGHT && !right) how++;     /* the left side is the next one */
        if (how >= 0) {
            while (special[how].game < 0 && how + 1 < (int)(sizeof special / sizeof *special) && special[how + 1].map == l->bgsc && special[how + 1].game == iram[0x2EA]) how++;
            continue_by(l, g, y0, y1, right, special[how].how & (ONLY_RIGHT - 1));
            continue;
        }
        /* a thing on empty ground, or on a small pattern, stays one, but all of it is shown */
        int empty = even_column(r, l, y0, y1, edge) && (!moves || (even_column(r, l, y0, y1, edge - step) && even_column(r, l, y0, y1, edge - 2 * step)));
        if (empty || moves) {
            /* how many columns in a row are even; how many are like the one four before? */
            int x = edge, run = empty ? 3 : 0, fours = 0, from = 0;
            for (int k = 7; k >= 0; k--) fours = same_map_columns(r, l, y0, y1, edge - k * step, edge - (k + 4) * step) ? fours + 1 : 0;
            for (int n = 0; n < SIDE; n++) {
                if (run < 3 && fours < 8) {
                    x += step;
                    run = even_column(r, l, y0, y1, x) ? run + 1 : 0;
                    fours = same_map_columns(r, l, y0, y1, x, x - 4 * step) ? fours + 1 : 0;
                    from = n + 1;
                }
                int at = run >= 3 || from == n + 1 ? x : x - 3 * step + (n - from) % 4 * step;
                for (int y = y0; y < y1; y++) out[y][right ? SIDE + n : SIDE - 1 - n] = entry(r, l, at, y);
            }
            continue;
        }
        int turns = 0;                  /* five columns in a row, with the last two of the screen among them, in which two take turns */
        for (int k = -4, run = 0; k <= 1; k++) {
            run = same_map_columns(r, l, y0, y1, edge + k * step, edge + (k + 2) * step) ? run + 1 : 0;
            turns |= run >= 3;
        }
        if (turns) {
            for (int y = y0; y < y1; y++) for (int n = 0; n < SIDE; n++) out[y][right ? SIDE + n : SIDE - 1 - n] = g[y][n & 1 ? edge : edge - step];
            continue;
        }
        if (painted(g, y0, y1)) { mirror(l, g, y0, y1, right, STRIP); continue; }
        if (same_columns(g, y0, y1, edge, edge - step)) {
            for (int y = y0; y < y1; y++) for (int n = 0; n < SIDE; n++) out[y][right ? SIDE + n : SIDE - 1 - n] = g[y][edge];
            continue;
        }
        if (goes_on(r, l, y0, y1, right)) {
            for (int y = y0; y < y1; y++)
                for (int n = 0; n < SIDE; n++) out[y][right ? SIDE + n : SIDE - 1 - n] = entry(r, l, edge + step * (n + 1), y);
            continue;
        }
        if (grow_side(g, y0, y1, right, out) * 20 > (y1 - y0) * 24) mirror(l, g, y0, y1, right, STRIP);
    }
}

/* The hall of Megaton Punch. The spectators at the back repeat after 14 columns, and 7 rows lower 8 columns farther.
 * In front of them are a stand on both sides and the floor, see hall_pixels. */
static int in_hall(const ppu_regs_t *r) {
    return bwram[0x1390] == 11 && r->bgsc[0] == 0x48 && r->bgsc[1] == 0x4C &&
           (ppu_map_entry(r, 1, 0, 4) & 0x3FF) == 0x13 && (ppu_map_entry(r, 0, 6, 6) & 0x3FF) == 8;
}
static int hall(const ppu_regs_t *r, layer_t *l) {
    static const uint16_t cloud[2][3][3] = {{{0, 0x8C9F, 0x0C9D}, {0, 0, 0x8C9F}, {0, 0, 0}}, {{0x0C9D, 0x0C9D, 0xCC9F}, {0x0C9D, 0xCC9F, 0}, {0xCC9F, 0, 0}}};
    if (l->bg != 1 || !in_hall(r)) return 0;
    int x0 = ((l->x + 8) & 31) - 8, y0 = ((l->y + 8) & 31) - 8;         /* it shakes */
    for (int k = 0; k < ROWS; k++)
        for (int n = 0; n < 2 * SIDE; n++) {
            int x = x0 + (n < SIDE ? n - SIDE : n - SIDE + COLS), y = y0 + k;
            uint16_t e;
            y = y < 0 ? 0 : y;
            if (x >= 0 && x < COLS) e = ppu_map_entry(r, 1, x, y);
            else if (y < 4) {
                int near = x < 0 ? x + 3 : x - COLS;
                e = ppu_map_entry(r, 1, (x + 56) % 28, y);
                if (y < 3 && near >= 0 && near < 3 && cloud[x > 0][y][near]) e = cloud[x > 0][y][near];
            } else e = ppu_map_entry(r, 1, (x + 56 + 8 * ((y - 4) / 7)) % 14, 4 + (y - 4) % 7);
            l->side[k][n] = e;
        }
    return 1;
}

/* The stand on the left of the hall is a group of figures, 48 pixels wide. It comes nearer 45 pixels farther out and 29 lines
 * lower, as the edge of the floor slants, so tiles cannot show it: it is put together from pixels. Each group hides where the
 * one behind it is cut. The right side is the same in a mirror. */
#define GROUP_W 48
#define GROUP_TOP 96
#define GROUP_H 80
#define STEP_X 45
#define STEP_Y 29
#define DARK 0x41                       /* between the figures */
#define FOOT 0x28                       /* below them */
#define EDGE 0x2C                       /* of the floor */
#define HALL_ROWS 256
#define HALL_IN 4                       /* columns within the original picture, which the console is likely to hide */

static uint8_t pixel(const ppu_regs_t *r, uint16_t e, int x, int y) {      /* of layer 1: 4 bits and its palette */
    int a = ((r->bgnba[0] & 15) << 12) + (e & 0x3FF) * 16 + (e & 0x8000 ? 7 - (y & 7) : y & 7), b = e & 0x4000 ? x & 7 : 7 - (x & 7);
    int low = vram[a & 0x7FFF], high = vram[(a + 8) & 0x7FFF];
    int c = (low >> b & 1) | (low >> (b + 8) & 1) << 1 | (high >> b & 1) << 2 | (high >> (b + 8) & 1) << 3;
    return c ? c | (e >> 6 & 0x70) : 0;
}

static uint8_t hall_side[HALL_ROWS][8 * SIDE + HALL_IN];        /* the left side; the last columns are 0 to 3 of the picture */
static void stamp(int x, int y, uint8_t c) {
    x += 8 * SIDE;
    if (c && x >= 0 && x < 8 * SIDE + HALL_IN && y >= 0 && y < HALL_ROWS) hall_side[y][x] = c;
}

static void make_hall(const ppu_regs_t *r) {
    static const uint16_t floor[] = {0xC9E, 0xCAE, 0xCBE, 0xCCE, 0xCDC, 0xCEE, 0xCF2, 0xC66, 0xCF2};      /* from row 21 */
    static uint8_t group[GROUP_H][GROUP_W];
    memset(hall_side, 0, sizeof hall_side);
    for (int y = 0; y < GROUP_H; y++)
        for (int x = 0; x < GROUP_W; x++) {
            int v = GROUP_TOP + y, inside = (x - 2) * STEP_Y <= (174 - v) * STEP_X;    /* with the edge of the floor */
            uint8_t c = inside ? pixel(r, ppu_map_entry(r, 0, x >> 3, v >> 3), x, v) : 0;
            if (c && x < 4 && v >= 119 && v < 140) c = DARK;        /* no bits of a figure that is not there */
            if (x >= 44 && v >= 143) c = 0;                         /* nor of the line at the end of the hall */
            group[y][x] = c;
        }
    for (int y = 0; y < HALL_ROWS; y++)
        for (int x = -8 * SIDE; x < HALL_IN; x++) {
            uint8_t c = 0;
            int above = (174 - y) * STEP_X - (x - 2) * STEP_Y;      /* the edge of the floor */
            if (x >= 0) c = y >= GROUP_TOP && y < GROUP_TOP + GROUP_H ? group[y - GROUP_TOP][x] : 0;
            if (c) ;
            else if (x >= 0) c = pixel(r, ppu_map_entry(r, 0, 0, y >> 3), x, y);
            else if (above >= 0) c = above < 2 * STEP_X ? EDGE : above < 6 * STEP_X ? FOOT : 0;
            else {
                int row = y >> 3;
                c = pixel(r, floor[row < 21 ? 0 : row > 29 ? 8 : row - 21], x, y);
            }
            hall_side[y][x + 8 * SIDE] = c;
        }
    /* The last line between the boards of the floor goes on. Its colours are those of the next one, whose middle is the
     * darkest pixel near the place where it is expected. */
    for (int y = 194; y <= 224; y++) {
        int near = 33 - (y - 193) * 14 / 15, to = 2 - (y - 193) * 119 / 100, from = near;
        uint8_t c[7];
        for (int k = 0; k < 7; k++) c[k] = pixel(r, ppu_map_entry(r, 0, (near - 3 + k) >> 3, y >> 3), near - 3 + k, y);
        for (int k = 1; k < 6; k++) if (c[k] < c[from - near + 3]) from = near - 3 + k;
        for (int k = -1; k < 2; k++) if (to + k < 0) stamp(to + k, y, c[from - near + 3 + k]);
    }
    for (int k = 1; GROUP_TOP + k * STEP_Y < HALL_ROWS; k++) {
        /* Toad looks over the shoulders of the next group */
        for (int y = 129; y < 172; y++)
            for (int x = 32; x < 47; x++) {
                int own = y < 137 || (x >= 38 && y < 143);
                uint8_t c = own ? group[y - GROUP_TOP][x] : DARK;
                stamp(x - 47 - (k - 1) * STEP_X, y - 11 + (k - 1) * STEP_Y, c);
            }
        for (int y = 0; y < GROUP_H; y++)
            for (int x = 0; x < GROUP_W; x++) stamp(x - k * STEP_X, GROUP_TOP + y + k * STEP_Y, group[y][x]);
    }
}

/* Line y of what is beside a layer, if that is not made of tiles: colours, 0 is none. at: which of them is at the left edge
 * of the map; on the right it is the same in a mirror. */
const uint8_t *grow_pixels(const ppu_regs_t *r, int bg, int y, int *at) {
    static int made, is_hall;
    if (bg != 0 || bwram[0x1390] != 11) return NULL;
    if (made != now) {
        made = now;
        is_hall = in_hall(r);
        if (is_hall) make_hall(r);
    }
    *at = 8 * SIDE;
    y = ((y + 16) & 255) - 16;                          /* it shakes */
    return is_hall && r->bgsc[0] == 0x48 ? hall_side[y < 0 ? 0 : y] : NULL;
}

/* The sun at the end of Revenge of Meta Knight exists once: on its left are the sky and the sea of the right edge. */
static void one_sun(layer_t *l, const grid_t g) {
    if (bwram[0x1390] != 8 || iram[0x2EA] != 4 || l->bg || l->bgsc != 0x48 || l->x || (g[6][0] & 0x3FF) != 0x00E) return;        /* 0x00E: its sky, if it is not a small picture */
    for (int y = 0; y < ROWS; y++)
        for (int n = 0; n < SIDE; n++) l->side[y][SIDE - 1 - n] = g[y][30 - n % 7];
}

static void look_at(const ppu_regs_t *r, layer_t *l) {
    static int seen[0x400], looking;
    grid_t g;
    uint32_t hash = now - l->moved < STILL;
    int words = 4 * bits_of(r, l->bg), base = (r->bgnba[l->bg >> 1] >> (l->bg & 1) * 4 & 15) << 12;
    looking++;
    for (int y = 0; y < ROWS; y++)
        for (int x = 0; x < COLS; x++) {
            g[y][x] = ppu_map_entry(r, l->bg, l->x + x, l->y + y);
            hash = (hash ^ g[y][x]) * 16777619u;
            int tile = g[y][x] & 0x3FF;
            if (seen[tile] == looking) continue;
            seen[tile] = looking;                       /* its graphics may come later than the map */
            for (int k = 0; k < words; k++) hash = (hash ^ vram[(base + tile * words + k) & 0x7FFF]) * 16777619u;
        }
    hash += l->x * 64 + l->y;
    if (hash == l->hash) return;
    l->hash = hash;
    if (wall(r, l) || flag(r, l, g) || scattered(r, l, g) || starry_wall(r, l, g) || clouds(r, l) || treasures(r, l, g) || hall(r, l)) return;
    learn(g, 0);
    for (int i = 0; i < nids; i++) look_of(r, l->bg, ids[i], &looks[i]);
    for (int y = 0; y < ROWS;) {
        int p = 0, end = y + 1;
        while (p < COLS && g[y][p] == g[y][0]) p++;
        int even = p == COLS;
        for (; end < ROWS; end++) {
            for (p = 0; p < COLS && g[end][p] == g[end][0]; p++) ;
            if ((p == COLS) != even) break;
        }
        band(r, l, g, y, end);
        y = end;
    }
    one_sun(l, g);
    learn(g, 1);
}

/* the tile of a layer at x, y pixels in its map, which is not on the screen but beside it */
uint16_t grow_tile(const ppu_regs_t *r, int bg, int x, int y) {
    layer_t *l = NULL, *old = layers;
    int h = r->hofs[bg], v = (r->vofs[bg] >> 3), ty = y >> 3;
    for (int i = 0; i < LAYERS; i++) {
        layer_t *k = &layers[i];
        if (k->used && k->bg == bg && k->bgsc == r->bgsc[bg] && (k->used < now || ((ty - k->y) & 63) < ROWS)) {
            /* the same map may be on the screen twice */
            if (!l || (((ty - l->y) & 63) >= ROWS && ((ty - k->y) & 63) < ROWS)) l = k;
        }
        if (k->used < old->used) old = k;
    }
    if (!l) {
        l = old;
        memset(l, 0, sizeof *l);
        l->bg = bg;
        l->bgsc = r->bgsc[bg];
        l->h = h;
    }
    if (l->used != now) {
        if (l->used < now - 1 || l->bgmode != r->bgmode) l->moved = 0;       /* another scene */
        else if (l->h != h) l->moved = now;
        l->bgmode = r->bgmode;
        l->used = now;
        l->h = h;
        l->x = h >> 3;
        l->y = v;
        look_at(r, l);
    }
    int row = (ty - l->y) & 63, c = ((int)((uint32_t)(x - l->h - PIC_W / 2) << 22) >> 22) + PIC_W / 2 + (l->h & 7);
    c >>= 3;
    if (row >= ROWS || (c >= 0 && c < COLS) || c < -SIDE || c >= COLS + SIDE) return ppu_map_entry(r, bg, x >> 3, ty);
    return l->side[row][c < 0 ? c + SIDE : c - COLS + SIDE];
}
