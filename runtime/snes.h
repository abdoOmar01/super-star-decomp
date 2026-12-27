/* Shared state and helpers for the Kirby Super Star runtime.
 *
 * The machine
 * -----------
 * The cartridge has a processor of its own, the SA-1, and nearly the whole game
 * runs there. The processor of the console (S-CPU) does what only it can do:
 * picture, sound, controllers. It mostly waits for orders from the SA-1.
 *
 *   sa1.c    SA-1: registers, memory as it sees it, its interpreter
 *   scpu.c   S-CPU: memory, DMA, timing of the picture lines, its interpreter
 *   ppu.c    picture
 *   sound.c  sound, with the SPC700 and DSP in apu/
 *
 * Time is counted in master clocks (21.477 MHz). The SA-1 leads: every few
 * instructions sync() lets the S-CPU, and with it all the rest, catch up. The
 * S-CPU keeps nothing on the C stack between instructions.
 *
 * Code and data locations are 24-bit addresses. Both processors see the 4 MB of
 * ROM in $C0-$FF, and its halves of 32 KB in $00-$3F and $80-$BF.
 */
#ifndef SS_SNES_H
#define SS_SNES_H

#include <stdint.h>
#include <stdio.h>
#include <setjmp.h>

/* ---- processors ---- */
typedef struct {
    uint16_t a, x, y, s, d, pc;
    uint8_t db, pb;
    uint8_t fc, fz, fi, fd, fx, fm, fv, fn;     /* 0 or 1 */
    uint8_t e;                                  /* emulation mode */
    uint8_t waiting, stopped;                   /* WAI, STP */
} regs_t;

extern regs_t scpu, sa1;

/* ---- memory ---- */
#define ROM_SIZE 0x400000
#define WRAM_SIZE 0x20000
#define IRAM_SIZE 0x800
#define BWRAM_SIZE 0x2000
extern const uint8_t rom[ROM_SIZE];
extern uint8_t wram[WRAM_SIZE];         /* $7E-$7F, S-CPU only */
extern uint8_t iram[IRAM_SIZE];         /* in the SA-1: $3000-$37FF, for the SA-1 also $0000 */
extern uint8_t bwram[BWRAM_SIZE];       /* $6000-$7FFF; the last 256 bytes are the save file */

uint8_t scpu_read(uint32_t a);
void scpu_write(uint32_t a, uint8_t v);
uint8_t sa1_read(uint32_t a);
void sa1_write(uint32_t a, uint8_t v);

/* ---- time ---- */
extern uint64_t cycles;                 /* of the SA-1, in master clocks */
extern uint64_t next_event;             /* cycles value at which sync() must run */
void sync(uint32_t pc);

void fatal(const char *fmt, ...);
extern int verbose;

#endif
