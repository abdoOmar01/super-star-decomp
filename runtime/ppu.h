/* The picture unit, for ppu.c and what draws wide pictures. */
#ifndef PPU_H
#define PPU_H
#include <stdint.h>

/* what shapes a line; HDMA changes some of it from line to line */
typedef struct {
    uint8_t inidisp, obsel, bgmode, mosaic, bgsc[4], bgnba[2], m7sel, setini;
    uint8_t wsel[3], wh[4], wbglog, wobjlog, tm, ts, tmw, tsw, cgwsel, cgadsub;
    uint16_t hofs[4], vofs[4], fixed;           /* fixed: colour, 5 bits each of blue, green, red */
    int16_t m7[4], m7x, m7y, m7hofs, m7vofs;
} ppu_regs_t;

extern ppu_regs_t ppu;
extern uint16_t vram[0x8000];
extern uint16_t cgram[256];
extern uint8_t oam[544];

/* one entry of a layer's tile map, tx and ty in tiles */
uint16_t ppu_map_entry(const ppu_regs_t *r, int bg, int tx, int ty);
/* columns x0 to x1 of a line; what is not in 0..255 is the wide part, see wide.c */
void ppu_render(int row, int x0, int x1, uint32_t *out);
#endif
