/* Sound: the memory and timers of the SPC700, and the way from its samples to ours. */
#include <stdlib.h>
#include <string.h>
#include "snes.h"
#include "runtime.h"
#include "apu/apu.h"

#define MASTER_HZ 21477272
#define SPC_HZ 1025280          /* 32 cycles per sample */
#define SAMPLE_HZ (SPC_HZ / 32)

static Apu apu;
static Spc *spc;
static Dsp *dsp;
static uint64_t apu_time;       /* master clocks up to which it has run */
static int64_t due;             /* in SPC cycles * MASTER_HZ */

int apu_silent;
double apu_stretch = 1;

/* the program in the chip that waits for the first upload */
static const uint8_t boot_rom[0x40] = {
    0xCD, 0xEF, 0xBD, 0xE8, 0x00, 0xC6, 0x1D, 0xD0, 0xFC, 0x8F, 0xAA, 0xF4, 0x8F, 0xBB, 0xF5, 0x78,
    0xCC, 0xF4, 0xD0, 0xFB, 0x2F, 0x19, 0xEB, 0xF4, 0xD0, 0xFC, 0x7E, 0xF4, 0xD0, 0x0B, 0xE4, 0xF5,
    0xCB, 0xF4, 0xD7, 0x00, 0xFC, 0xD0, 0xF3, 0xAB, 0x01, 0x10, 0xEF, 0x7E, 0xF4, 0x10, 0xEB, 0xBA,
    0xF6, 0xDA, 0x00, 0xBA, 0xF4, 0xC4, 0xF4, 0xDD, 0x5D, 0xD0, 0xDB, 0x1F, 0x00, 0x00, 0xC0, 0xFF
};

/* ---- samples ---- */
#define OUT_MAX 8192            /* stereo pairs */
static int16_t out[OUT_MAX][2];
static int out_count;
uint8_t apu_unread[4];                  /* commands the sound program has not looked at */
static int16_t history[4][2];
static double phase;

static double curve(double a, double b, double c, double d, double t) {
    return b + 0.5 * t * (c - a + t * (2 * a - 5 * b + 4 * c - d + t * (3 * (b - c) + d - a)));
}

static void new_sample(int16_t left, int16_t right) {
    if (apu_silent) return;
    memmove(history, history + 1, sizeof history[0] * 3);
    history[3][0] = left;
    history[3][1] = right;
    double advance = (double)SAMPLE_HZ / (APU_RATE * apu_stretch);
    for (; phase < 1; phase += advance) {
        if (out_count == OUT_MAX) continue;
        for (int side = 0; side < 2; side++) {
            double v = curve(history[0][side], history[1][side], history[2][side], history[3][side], phase);
            out[out_count][side] = v < -32768 ? -32768 : v > 32767 ? 32767 : (int16_t)v;
        }
        out_count++;
    }
    phase -= 1;
}

int apu_take_samples(int16_t *to, int max) {
    int n = out_count < max ? out_count : max;
    memcpy(to, out, n * sizeof out[0]);
    memmove(out, out + n, (out_count - n) * sizeof out[0]);
    out_count -= n;
    return n;
}

/* ---- memory ---- */
static void one_cycle(void) {
    if (!(apu.cycles & 31)) {
        int at = dsp->sampleOffset & 0x3FF;
        dsp_cycle(dsp);
        new_sample(dsp->sampleBuffer[at * 2], dsp->sampleBuffer[at * 2 + 1]);
    }
    for (int i = 0; i < 3; i++) {
        Timer *t = &apu.timer[i];
        if (!t->cycles) {
            t->cycles = i == 2 ? 16 : 128;
            if (t->enabled && ++t->divider == t->target) {
                t->divider = 0;
                t->counter = (t->counter + 1) & 15;
            }
        }
        t->cycles--;
    }
    apu.cycles++;
}

static uint8_t spc_get(void *unused, uint16_t a) {
    (void)unused;
    one_cycle();
    switch (a) {
    case 0xF0: case 0xF1: case 0xFA: case 0xFB: case 0xFC: return 0;
    case 0xF2: return apu.dsp_address;
    case 0xF3: return dsp_read(dsp, apu.dsp_address & 0x7F);
    case 0xF4: case 0xF5: case 0xF6: case 0xF7: apu_unread[a - 0xF4] = 0;     /* fallthrough */
    case 0xF8: case 0xF9: return apu.in[a - 0xF4];
    case 0xFD: case 0xFE: case 0xFF: {
        uint8_t v = apu.timer[a - 0xFD].counter;
        apu.timer[a - 0xFD].counter = 0;
        return v;
    }
    }
    return apu.rom_readable && a >= 0xFFC0 ? boot_rom[a - 0xFFC0] : apu.ram[a];
}

static void spc_put(void *unused, uint16_t a, uint8_t v) {
    (void)unused;
    one_cycle();
    switch (a) {
    case 0xF1:
        for (int i = 0; i < 3; i++) {
            if (!apu.timer[i].enabled && (v >> i & 1)) apu.timer[i].divider = apu.timer[i].counter = 0;
            apu.timer[i].enabled = v >> i & 1;
        }
        if (v & 0x10) apu.in[0] = apu.in[1] = 0;
        if (v & 0x20) apu.in[2] = apu.in[3] = 0;
        apu.rom_readable = v >> 7;
        break;
    case 0xF2: apu.dsp_address = v; break;
    case 0xF3: if (apu.dsp_address < 0x80) dsp_write(dsp, apu.dsp_address, v); break;
    case 0xF4: case 0xF5: case 0xF6: case 0xF7: apu.out[a - 0xF4] = v; break;
    case 0xF8: case 0xF9: apu.in[a - 0xF4] = v; break;
    case 0xFA: case 0xFB: case 0xFC: apu.timer[a - 0xFA].target = v; break;
    }
    apu.ram[a] = v;
}

static void spc_wait(void *unused, bool waiting) { (void)unused; (void)waiting; one_cycle(); }

/* ---- for the rest of the machine ---- */
void apu_reset(void) {
    if (!spc) {
        spc = spc_init(NULL, spc_get, spc_put, spc_wait);
        dsp = dsp_init(&apu);
    }
    memset(&apu, 0, sizeof apu);
    apu.rom_readable = true;
    spc_reset(spc, true);
    dsp_reset(dsp);
    apu_time = 0;
    due = 0;
}

/* cycles of each instruction; branches that are taken need more */
static const uint8_t lengths[256] = {
    2, 8, 4, 5, 3, 4, 3, 6, 2, 6, 5, 4, 5, 4, 6, 8, 2, 8, 4, 5, 4, 5, 5, 6, 5, 5, 6, 5, 2, 2, 4, 6,
    2, 8, 4, 5, 3, 4, 3, 6, 2, 6, 5, 4, 5, 4, 5, 4, 2, 8, 4, 5, 4, 5, 5, 6, 5, 5, 6, 5, 2, 2, 3, 8,
    2, 8, 4, 5, 3, 4, 3, 6, 2, 6, 4, 4, 5, 4, 6, 6, 2, 8, 4, 5, 4, 5, 5, 6, 5, 5, 4, 5, 2, 2, 4, 3,
    2, 8, 4, 5, 3, 4, 3, 6, 2, 6, 4, 4, 5, 4, 5, 5, 2, 8, 4, 5, 4, 5, 5, 6, 5, 5, 5, 5, 2, 2, 3, 6,
    2, 8, 4, 5, 3, 4, 3, 6, 2, 6, 5, 4, 5, 2, 4, 5, 2, 8, 4, 5, 4, 5, 5, 6, 5, 5, 5, 5, 2, 2, 12, 5,
    3, 8, 4, 5, 3, 4, 3, 6, 2, 6, 4, 4, 5, 2, 4, 4, 2, 8, 4, 5, 4, 5, 5, 6, 5, 5, 5, 5, 2, 2, 3, 4,
    3, 8, 4, 5, 4, 5, 4, 7, 2, 5, 6, 4, 5, 2, 4, 9, 2, 8, 4, 5, 5, 6, 6, 7, 4, 5, 5, 5, 2, 2, 8, 3,
    2, 8, 4, 5, 3, 4, 3, 6, 2, 4, 5, 3, 4, 3, 4, 3, 2, 8, 4, 5, 4, 5, 5, 6, 3, 4, 5, 4, 2, 2, 4, 3,
};

/* An instruction is only run when it is over by then. Nearly all of them use the
 * ports in their last cycle, so both sides see each other's values in time. */
void apu_catchup(uint64_t to) {
    if (to <= apu_time) return;
    due += (int64_t)(to - apu_time) * SPC_HZ;
    apu_time = to;
    for (;;) {
        uint16_t pc = spc->pc;
        int length = spc->resetWanted ? 8 : lengths[apu.rom_readable && pc >= 0xFFC0 ? boot_rom[pc - 0xFFC0] : apu.ram[pc]];
        if (due < (int64_t)length * MASTER_HZ) break;
        uint32_t before = apu.cycles;
        spc_runOpcode(spc);
        due -= (int64_t)(apu.cycles - before) * MASTER_HZ;
    }
}

uint8_t apu_read(int port) { return apu.out[port & 3]; }
void apu_write(int port, uint8_t v) {
    if (apu.in[port & 3] != v) apu_unread[port & 3] = 1;
    apu.in[port & 3] = v;
}

/* After a picture was held, commands can follow each other faster than the sound program looks for
 * them. Then it runs ahead until it has seen the last one, and later waits for the rest to catch up. */
void apu_let_read(int port, uint64_t now) {
    uint64_t most = now + MASTER_HZ / 125;
    while (apu_unread[port & 3] && apu_time < most) apu_catchup(apu_time + 1000);
}

size_t apu_state(uint8_t *buf, int save) {
    size_t o = 0;
    if (buf && save) {          /* no pointers in the file: equal states are equal files */
        spc->read = NULL;
        spc->write = NULL;
        spc->idle = NULL;
        dsp->apu = NULL;
    }
    STATE_FIELD(buf, o, save, apu);
    STATE_FIELD(buf, o, save, *spc);
    STATE_FIELD(buf, o, save, *dsp);
    STATE_FIELD(buf, o, save, apu_time);
    STATE_FIELD(buf, o, save, due);
    if (buf) {
        spc->mem = NULL;
        spc->read = spc_get;
        spc->write = spc_put;
        spc->idle = spc_wait;
        dsp->apu = &apu;
    }
    return o;
}
