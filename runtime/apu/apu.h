/* What spc.c and dsp.c need to know of the sound processor's surroundings, see ../sound.c. */
#ifndef APU_H
#define APU_H
#include <stdint.h>
#include <stdbool.h>

typedef struct Apu Apu;
#include "spc.h"
#include "dsp.h"

typedef struct { uint8_t cycles, divider, target, counter; bool enabled; } Timer;

struct Apu {
    uint8_t ram[0x10000];
    bool rom_readable;
    uint8_t dsp_address;
    uint8_t in[6];              /* written by the S-CPU; the last two are only memory */
    uint8_t out[4];
    Timer timer[3];
    uint32_t cycles;
};
#endif
