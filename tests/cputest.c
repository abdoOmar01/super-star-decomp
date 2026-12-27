/* Runs the processor cores against SingleStepTests, see tools/cputest.py.
 * Input: one test per line, numbers in decimal.
 *   65816:  pc s p a x y db d pb e  n (address value)*n  -> the same after it, cycles
 *   spc700: pc a x y sp psw         n (address value)*n  -> the same after it, cycles */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "snes.h"
#include "apu/spc.h"

static regs_t regs;
static uint8_t memory[1 << 24];
static long used;
static uint8_t get(uint32_t a) { used++; return memory[a & 0xFFFFFF]; }
static void put(uint32_t a, uint8_t v) { used++; memory[a & 0xFFFFFF] = v; }
#define R regs
#define RD(a) get(a)
#define WR(a, v) put(a, v)
#define IDLE() (used++)
#define JUMPED()
#define BRANCHED()
#define OP static inline
#include "cpu65816.inc"

/* the same instruction with the code that tools/recomp.py writes for it. -> 0: it leaves that one to the interpreter */
#define sa1 regs
static int step_recompiled(void) {
    switch (fetch8()) {
#include "ops.inc"
    default: return 0;
    }
    return 1;
}
#undef sa1

static uint8_t spc_get(void *m, uint16_t a) { (void)m; return get(a); }
static void spc_put(void *m, uint16_t a, uint8_t v) { (void)m; put(a, v); }
static void spc_wait(void *m, bool w) { (void)m; (void)w; used++; }

static long number(void) { long v = 0; if (scanf("%ld", &v) != 1) exit(3); return v; }

int main(int argc, char **argv) {
    int is_spc = argc > 1 && !strcmp(argv[1], "spc700"), n_regs = is_spc ? 6 : 10, recompiled = argc > 1 && !strcmp(argv[1], "recompiled"), left_out = 0;
    char name[64];
    Spc *spc = spc_init(NULL, spc_get, spc_put, spc_wait);
    static uint32_t place[2][256];
    while (scanf("%63s", name) == 1) {
        long before[10], after[10], now[10];
        for (int i = 0; i < n_regs; i++) before[i] = number();
        int n = number();
        for (int i = 0; i < n; i++) { place[0][i] = number(); memory[place[0][i]] = number(); }
        for (int i = 0; i < n_regs; i++) after[i] = number();
        used = 0;
        if (is_spc) {
            spc->pc = before[0]; spc->a = before[1]; spc->x = before[2]; spc->y = before[3]; spc->sp = before[4];
            uint8_t p = before[5];
            spc->n = p >> 7; spc->v = p >> 6 & 1; spc->p = p >> 5 & 1; spc->b = p >> 4 & 1;
            spc->h = p >> 3 & 1; spc->i = p >> 2 & 1; spc->z = p >> 1 & 1; spc->c = p & 1;
            spc->stopped = spc->resetWanted = false;
            spc_runOpcode(spc);
            long s[] = {spc->pc, spc->a, spc->x, spc->y, spc->sp, spc->n << 7 | spc->v << 6 | spc->p << 5 | spc->b << 4 | spc->h << 3 | spc->i << 2 | spc->z << 1 | spc->c};
            memcpy(now, s, sizeof s);
        } else {
            memset(&regs, 0, sizeof regs);
            R.pc = before[0]; R.s = before[1]; R.a = before[3]; R.x = before[4]; R.y = before[5];
            R.db = before[6]; R.d = before[7]; R.pb = before[8]; R.e = before[9];
            set_p(before[2]);
            if (!recompiled) step();
            else left_out = !step_recompiled();
            long s[] = {R.pc, R.s, get_p(), R.a, R.x, R.y, R.db, R.d, R.pb, R.e};
            memcpy(now, s, sizeof s);
        }
        int bad = 0;
        for (int i = 0; i < n_regs; i++) if (now[i] != after[i]) bad = 1;
        int m = number();
        char wrong[128] = "";
        for (int i = 0; i < m; i++) {
            place[1][i] = number();
            int want = number();
            if (memory[place[1][i]] != want && !bad++) snprintf(wrong, sizeof wrong, " [%06X]=%02X, should be %02X", (unsigned)place[1][i], memory[place[1][i]], want);
        }
        long want = number();
        if (left_out) printf("LEFT %s\n", name);
        else if (bad) {
            printf("BAD %s:%s", name, wrong);
            for (int i = 0; i < n_regs; i++) printf(now[i] == after[i] ? " %lX" : " %lX(!%lX)", now[i], after[i]);
            putchar('\n');
        } else printf(used == want ? "ok %s\n" : "CYCLES %s: %ld, should be %ld\n", name, used, want);
        for (int i = 0; i < n; i++) memory[place[0][i]] = 0;
        for (int i = 0; i < m; i++) memory[place[1][i]] = 0;
    }
    return 0;
}
