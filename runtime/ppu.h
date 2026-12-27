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
#endif
