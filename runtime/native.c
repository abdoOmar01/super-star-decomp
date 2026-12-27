/* Runs the game on the SA-1: recompiled functions where there are any, else the
 * interpreter. The model is described in native.h. */
#include <stdlib.h>
#include <string.h>
#include "native.h"
#include "runtime.h"

int opt_interp;
int ssp;
fn_t next_fn;

/* ---- known functions ---- */
#define HASH 0x40000
static uint32_t hash_at[HASH];
static fn_t hash_fn[HASH];
static uint8_t some_here[1 << 21];      /* a bit for each address: is there a function or a hook? */
static int nhooks;

static uint32_t slot(uint32_t at) { return at * 2654435761u >> 14; }

void native_init(void) {
    for (const hook_t *h = hook_table; h->fn; h++, nhooks++) some_here[h->at >> 3] |= 1 << (h->at & 7);
    if (opt_interp) return;
    int n = 0;
    for (const known_t *k = known_functions; k->fn; k++) {
        uint32_t i = slot(k->at);
        while (hash_fn[i]) i = (i + 1) & (HASH - 1);
        hash_at[i] = k->at;
        hash_fn[i] = k->fn;
        some_here[k->at >> 5] |= 1 << (k->at >> 2 & 7);
        if (++n > HASH * 3 / 4) fatal("raise HASH");
    }
}

static inline int something_at(uint32_t pc) { return some_here[pc >> 3] >> (pc & 7) & 1; }

static fn_t lookup(uint32_t pc) {
    if (!something_at(pc) || sa1.e) return NULL;
    uint32_t at = pc << 2 | sa1.fm << 1 | sa1.fx;
    for (uint32_t i = slot(at); hash_fn[i]; i = (i + 1) & (HASH - 1))
        if (hash_at[i] == at) return hash_fn[i];
    return NULL;
}

/* ---- calls ---- */
#define SHADOW 1024
static struct { uint32_t ret; uint16_t s; } shadow[SHADOW];

int enter(uint32_t ret, uint16_t s) {
    if (ssp == SHADOW) fatal("calls are nested too deeply");
    shadow[ssp].ret = ret;
    shadow[ssp].s = s;
    return ssp++;
}

/* the live call that a return to the current address belongs to, -1 = none */
static int caller(void) {
    uint32_t pc = PC24;
    for (int k = ssp - 1; k >= 0; k--)
        if (shadow[k].ret == pc && shadow[k].s == sa1.s) return k;
    return -1;
}

void returns(void) {
    int k = caller();
    if (k >= 0) ssp = k; else next_fn = dispatch;
}

void run_trampoline(void) {
    while (next_fn) {
        /* its return address is gone from the stack: our caller goes on with the jump */
        if (ssp > 0 && shadow[ssp - 1].s <= sa1.s) { ssp--; return; }
        fn_t f = next_fn;
        next_fn = NULL;
        f();
    }
}

/* 0: the call did not come back here, its caller has to return as well */
int returned(int level) {
    run_trampoline();
    return ssp == level && !next_fn;
}

void dispatch(void) {
    fn_t f = lookup(PC24);
    if (f) f(); else interp();
}

/* ---- records for tools/disasm.py ---- */
static uint8_t *ran, *entered;          /* per address: a bit for each combination of M and X */
static struct { uint32_t pc; long count; } *missed;
#define MISSED 0x10000

void coverage_init(void) {
    ran = calloc(1 << 24, 1);
    entered = calloc(1 << 24, 1);
}
void misses_init(void) { missed = calloc(MISSED, sizeof *missed); }

static inline void mark(uint8_t *map) { if (map) map[PC24] |= 1 << (sa1.fm << 1 | sa1.fx); }

/* E: something jumps there in a way that cannot be seen in the code. X: instructions that ran; a
 * digit for each says how far away the next one is. Behind the address: M * 2 + X */
int coverage_write(const char *path) {
    FILE *f = fopen(path, "w");
    if (!f) return 0;
    for (int w = 0; w < 4; w++) {
        for (uint32_t a = 0; a < 1 << 24; a++)
            if (entered[a] >> w & 1) fprintf(f, "E %06X %d\n", a, w);
        for (uint32_t a = 0, last = 0; a < 1 << 24; a++) {
            if (!(ran[a] >> w & 1)) continue;
            if (last && a - last <= 4) fputc('0' + (int)(a - last), f);
            else fprintf(f, "%sX %06X %d ", last ? "\n" : "", a, w);
            last = a;
            uint32_t b = a + 1;
            while (b < 1 << 24 && b - a <= 4 && !(ran[b] >> w & 1)) b++;
            if (b == 1 << 24 || b - a > 4) { fputc('\n', f); last = 0; }
        }
    }
    return fclose(f) == 0;
}

static int by_count(const void *a, const void *b) {
    long x = ((const long *)a)[1], y = ((const long *)b)[1];
    return x < y ? 1 : x > y ? -1 : 0;
}

/* where the interpreter had to begin, and how many instructions it ran from there */
int misses_write(const char *path) {
    FILE *f = fopen(path, "w");
    if (!f) return 0;
    long (*list)[2] = calloc(MISSED, sizeof *list);
    int n = 0;
    for (int i = 0; i < MISSED; i++)
        if (missed[i].count) { list[n][0] = missed[i].pc; list[n++][1] = missed[i].count; }
    qsort(list, n, sizeof *list, by_count);
    fprintf(f, "%llu %llu\n", (unsigned long long)interpreted, (unsigned long long)recompiled);
    for (int i = 0; i < n; i++) fprintf(f, "%06lX %ld %ld\n", list[i][0] >> 2, list[i][0] & 3, list[i][1]);
    free(list);
    return fclose(f) == 0;
}

/* ---- interpreter ---- */
uint64_t interpreted, recompiled;

static void run_hooks(uint32_t pc) {
    for (int i = 0; i < nhooks; i++)
        if (hook_table[i].at == pc) hook_table[i].fn();
}

void interp(void) {
    int base = ssp;
    uint32_t begin = PC24 << 2 | sa1.fm << 1 | sa1.fx;
    long count = 0;
    mark(entered);
    for (;;) {
        uint32_t pc = PC24;
        if (something_at(pc)) {
            fn_t f = lookup(pc);
            if (f && ssp == base) { next_fn = f; break; }
            if (f) {
                f();
                run_trampoline();
                while (next_fn && ssp > base) run_trampoline();
                if (ssp < base || next_fn) break;
                continue;
            }
            if (nhooks) run_hooks(pc);
        }
        if (cycles >= next_event) sync(pc);
        mark(ran);
        uint8_t op = sa1_peek(pc);
        uint16_t s = sa1.s;
        count++;
        sa1_step();
        switch (op) {
        case 0x20: case 0xFC:
        case 0x22:
            /* frames whose return address was taken from the stack will never return */
            while (ssp > base && shadow[ssp - 1].s <= s) ssp--;
            enter((pc & 0xFF0000) | (uint16_t)(pc + (op == 0x22 ? 4 : 3)), s);
            if (op == 0xFC) mark(entered);
            continue;
        case 0x60: case 0x6B: case 0x40: {
            int k = caller();
            if (k >= 0) {
                ssp = k;
                if (k < base) goto out;
                continue;
            }
            mark(entered);
            break;
        }
        case 0x6C: case 0x7C: case 0xDC: mark(entered); break;
        case 0x4C: case 0x5C: break;
        case 0xCB: case 0xDB: next_event = cycles; continue;    /* WAI, STP: see sync() */
        default: continue;
        }
        /* a jump, maybe out of a frame that is dead */
        while (ssp > base && shadow[ssp - 1].s <= sa1.s) ssp--;
        if (ssp == base && base > 0 && shadow[base - 1].s <= sa1.s) { ssp--; next_fn = dispatch; break; }
    }
out:
    interpreted += count;
    if (missed && count) {
        uint32_t i = slot(begin) & (MISSED - 1);
        while (missed[i].count && missed[i].pc != begin) i = (i + 1) & (MISSED - 1);
        missed[i].pc = begin;
        missed[i].count += count;
    }
}

/* the interrupts of the SA-1; the game has none while it runs */
void native_interrupt(uint32_t pc, void (*begin)(void)) {
    uint16_t s = sa1.s;
    begin();
    int level = enter(pc, s);
    dispatch();
    if (!returned(level)) fatal("an interrupt did not return");
}

void sa1_run(void) {
    setjmp(top_jmp);                    /* a save state was loaded, or the SA-1 was started again */
    ssp = 0;
    next_fn = dispatch;
    for (;;) {
        run_trampoline();
        if (!next_fn) next_fn = dispatch;
    }
}
