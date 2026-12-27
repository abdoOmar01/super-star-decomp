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

/* What the rules below would get wrong. map0: map of the first layer, 0 is any; first: the map's first tile, 0 is any */
enum { REPEATS, FROM_LEFT = 32, FROM_RIGHT = 64, AROUND = 96, ONLY_RIGHT = 128 };
static const struct { int8_t mode, game, bg; uint8_t map, map0; uint16_t first; uint8_t how; } special[] = {
    {3, -1, 0, 0x3C, 0, 0, AROUND + 3}, {3, 2, 0, 0x3C, 0, 0, 3}, {3, 0, 2, 0x50, 0, 0, AROUND + 3}, {4, 0, 2, 0x50, 0, 0, AROUND + 3},     /* frames around text */
    {5, 2, 1, 0x48, 0, 0, REPEATS}, {5, 5, 1, 0x5A, 0, 0, REPEATS},     /* titles of Gourmet Race and Milky Way Wishes */
    {6, 1, 2, 0x58, 0, 0, 2}, {6, 4, 2, 0x58, 0, 0, 2},                 /* the wall around the maps */
    {8, 0, 1, 0x52, 0, 0, 14}, {8, 0, 1, 0x50, 0, 0x3C1E, 14},
    {8, 0, 1, 0x50, 0, 0, FROM_RIGHT + 14}, {8, 1, 0, 0x48, 0, 0, ONLY_RIGHT + 2}, {8, 1, 0, 0x48, 0, 0, 8},
                                   /* clouds at the end of Spring Breeze */
    {8, 6, 1, 0x28, 0, 0, 5}, {8, 6, 1, 0x2A, 0, 0, 6}, {8, 6, 0, 0x22, 0, 0, 6},                       /* end of The Arena */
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
