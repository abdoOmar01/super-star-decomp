/* The SA-1, the processor in the cartridge that runs the game: its registers,
 * memory as it sees it, time, and single instructions. See native.c for the rest. */
#include <stdlib.h>
#include <string.h>
#include "snes.h"
#include "native.h"
#include "runtime.h"

regs_t sa1;
uint8_t iram[IRAM_SIZE], bwram[BWRAM_SIZE];
uint64_t cycles, next_event;
int verbose;
jmp_buf top_jmp;

static struct {
    uint8_t ccnt, scnt;                 /* messages: to the SA-1, from it */
    uint8_t sie, cie;                   /* which interrupts are wanted: by the S-CPU, by the SA-1 */
    uint8_t to_scpu, to_sa1;            /* waiting interrupts, as in $2300 and $2301 */
    uint16_t reset_at, nmi_at, irq_at;  /* handlers of the SA-1 */
    uint16_t scpu_nmi_at, scpu_irq_at;
    uint8_t blocks[4];                  /* which MB of ROM shows where */
    uint8_t window;                     /* 8 KB of the battery memory at $6000 */
    uint8_t math;                       /* 0 multiply, 1 divide, 2 multiply and add */
    uint16_t ma, mb;
    uint64_t result;
    uint8_t overflow;
    uint8_t dma_control;
    uint32_t dma_from, dma_to;
    uint16_t dma_count;
} io;

/* ---- ROM ---- */
uint32_t rom_offset(uint32_t a) {
    if (a >= 0xC00000) return (uint32_t)(io.blocks[a >> 20 & 3] & 3) << 20 | (a & 0xFFFFF);
    int n = (a >> 21 & 1) | (a >> 23) << 1, block = io.blocks[n] & 0x80 ? io.blocks[n] & 3 : n;
    return (uint32_t)block << 20 | (a >> 1 & 0xF8000) | (a & 0x7FFF);
}

/* ---- registers ---- */
static void not_done(const char *what, uint16_t a, uint8_t v) { fatal("%s of the SA-1 is not implemented ($%04X = $%02X)", what, a, v); }

static void calculate(void) {
    int16_t a = io.ma;
    if (io.math & 2) {
        uint64_t sum = (io.result + (uint64_t)((int64_t)a * (int16_t)io.mb));
        io.overflow = (sum >> 40 & 1) << 7;
        io.result = sum & 0xFFFFFFFFFF;
        io.mb = 0;
    } else if (io.math & 1) {
        uint16_t rest = a, quotient = 0;
        if (io.mb) {
            int n = a, m = io.mb, r = n % m;
            if (r < 0) r += m;
            rest = r;
            quotient = (n - r) / m;
        }
        io.result = (uint32_t)rest << 16 | quotient;
        io.ma = io.mb = 0;
    } else {
        io.result = (uint32_t)((int32_t)a * (int16_t)io.mb);
        io.mb = 0;
    }
}

/* Where both processors want the same memory, the SA-1 has to wait. */
static int bus_wait[4];
static inline int busy(int at) {
    bus_wait[at] += bus_share[at];
    if (bus_wait[at] < 256) return 0;
    bus_wait[at] -= 256;
    return 1;
}
static inline void at_rom(void) { if (busy(AT_ROM)) cycles += 2; }
static inline void at_iram(void) { if (busy(AT_IRAM)) cycles += 4; }
static inline void at_bwram(void) { cycles += busy(AT_BWRAM) ? 6 : 2; }

static void run_dma(void) {
    int from = io.dma_control & 3, to_bwram = io.dma_control >> 2 & 1;
    for (; io.dma_count; io.dma_count--, io.dma_from++, io.dma_to++) {
        uint8_t v = from == 0 ? rom[rom_offset(io.dma_from)] : from == 1 ? bwram[io.dma_from % BWRAM_SIZE] : iram[io.dma_from & 0x7FF];
        if (to_bwram) bwram[io.dma_to % BWRAM_SIZE] = v;
        else iram[io.dma_to & 0x7FF] = v;
        cycles += from == 1 || to_bwram ? 4 : 2;
        if (from == 0 && to_bwram) cycles += busy(AT_BWRAM) ? 4 : 0;
        else if (from == 0) cycles += busy(AT_IRAM) ? 4 : busy(AT_ROM) ? 2 : 0;
        else cycles += busy(AT_BWRAM) ? 4 : busy(AT_IRAM) ? 2 : 0;
    }
    io.to_sa1 |= 0x20;
}

static void set_low(uint16_t *w, uint8_t v) { *w = (*w & 0xFF00) | v; }
static void set_high(uint16_t *w, uint8_t v) { *w = (*w & 0xFF) | v << 8; }

/* each register is there for one of the processors only */
void sa1_set_register_from_scpu(uint16_t a, uint8_t v) {
    switch (a) {
    case 0x2200:
        if ((io.ccnt & 0x20) && !(v & 0x20)) {  /* let go */
            uint8_t none[sizeof sa1] = {0};
            memcpy(&sa1, none, sizeof sa1);
            sa1.e = sa1.fi = sa1.fm = sa1.fx = 1;
            sa1.s = 0x1FF;
            sa1.pc = io.reset_at;
        }
        io.ccnt = v;
        if (v & 0x80) io.to_sa1 |= 0x80;
        if (v & 0x10) io.to_sa1 |= 0x10;
        break;
    case 0x2201: io.sie = v; break;
    case 0x2202: io.to_scpu &= ~(v & 0xA0); break;
    case 0x2203: set_low(&io.reset_at, v); break;
    case 0x2204: set_high(&io.reset_at, v); break;
    case 0x2205: set_low(&io.nmi_at, v); break;
    case 0x2206: set_high(&io.nmi_at, v); break;
    case 0x2207: set_low(&io.irq_at, v); break;
    case 0x2208: set_high(&io.irq_at, v); break;
    case 0x2220: case 0x2221: case 0x2222: case 0x2223: io.blocks[a & 3] = v; break;
    case 0x2224: if (v & 31) not_done("the memory window", a, v); break;
    case 0x2226: case 0x2228: case 0x2229: break;       /* write protection */
    default: not_done("a register", a, v);
    }
}

static void set_register(uint16_t a, uint8_t v) {
    switch (a) {
    case 0x2209:
        io.scnt = v;
        if (v & 0x80) io.to_scpu |= 0x80;
        break;
    case 0x220A: io.cie = v; break;
    case 0x220B: io.to_sa1 &= ~(v & 0xF0); break;
    case 0x220C: set_low(&io.scpu_nmi_at, v); break;
    case 0x220D: set_high(&io.scpu_nmi_at, v); break;
    case 0x220E: set_low(&io.scpu_irq_at, v); break;
    case 0x220F: set_high(&io.scpu_irq_at, v); break;
    case 0x2210: if (v & 3) not_done("the timer", a, v); break;
    case 0x2225: if (v) not_done("the memory window", a, v); break;
    case 0x2227: case 0x222A: break;                    /* write protection */
    case 0x2230: if (v & 0x20) not_done("the conversion of graphics", a, v); io.dma_control = v; break;
    case 0x2231: break;
    case 0x2232: io.dma_from = (io.dma_from & 0xFFFF00) | v; break;
    case 0x2233: io.dma_from = (io.dma_from & 0xFF00FF) | v << 8; break;
    case 0x2234: io.dma_from = (io.dma_from & 0xFFFF) | v << 16; break;
    case 0x2235: io.dma_to = (io.dma_to & 0xFFFF00) | v; break;
    case 0x2236: io.dma_to = (io.dma_to & 0xFF00FF) | v << 8; if ((io.dma_control & 0x84) == 0x80) run_dma(); break;
    case 0x2237: io.dma_to = (io.dma_to & 0xFFFF) | v << 16; if ((io.dma_control & 0x84) == 0x84) run_dma(); break;
    case 0x2238: set_low(&io.dma_count, v); break;
    case 0x2239: set_high(&io.dma_count, v); break;
    case 0x2250: io.math = v; if (v & 2) io.result = 0; break;
    case 0x2251: set_low(&io.ma, v); break;
    case 0x2252: set_high(&io.ma, v); break;
    case 0x2253: set_low(&io.mb, v); break;
    case 0x2254: set_high(&io.mb, v); calculate(); break;
    default: not_done("a register", a, v);
    }
}

uint8_t sa1_register_for_scpu(uint16_t a) {
    if (a == 0x2300) return io.to_scpu | (io.scnt & 0x5F);
    if (a == 0x230E) return 0x23;
    return 0;
}

static uint8_t get_register(uint16_t a) {
    if (a == 0x2301) return io.to_sa1 | (io.ccnt & 15);
    if (a >= 0x2306 && a <= 0x230A) return io.result >> (a - 0x2306) * 8;
    if (a == 0x230B) return io.overflow;
    not_done("reading a register", a, 0);
    return 0;
}

int sa1_interrupts_scpu(void) { return (io.to_scpu & io.sie & 0xA0) != 0; }
int scpu_vector(int nmi, uint16_t *handler) {
    if (!(io.scnt & (nmi ? 0x10 : 0x40))) return 0;
    *handler = nmi ? io.scpu_nmi_at : io.scpu_irq_at;
    return 1;
}

/* ---- memory ---- */
uint8_t sa1_read(uint32_t address) {
    uint16_t a = address;
    uint8_t b = address >> 16;
    if (b >= 0xC0 || (a >= 0x8000 && !(b & 0x40))) { at_rom(); return rom[rom_offset(address)]; }
    if (b & 0x40) {
        if (b >= 0x60) fatal("the SA-1 reads the bitmap at %06X (at %02X:%04X)", address, sa1.pb, sa1.pc);
        at_bwram();
        return bwram[address % BWRAM_SIZE];
    }
    if (a < 0x800 || (a >= 0x3000 && a < 0x3800)) { at_iram(); return iram[a & 0x7FF]; }
    if (a >= 0x6000) { at_bwram(); return bwram[a & 0x1FFF]; }
    if (a >= 0x2200 && a < 0x2400) return get_register(a);
    return 0;
}

void sa1_write(uint32_t address, uint8_t v) {
    uint16_t a = address;
    uint8_t b = address >> 16;
    if (b & 0x40) {
        if (b < 0x60) { at_bwram(); bwram[address % BWRAM_SIZE] = v; }
        return;
    }
    if (a < 0x800 || (a >= 0x3000 && a < 0x3800)) { at_iram(); iram[a & 0x7FF] = v; }
    else if (a >= 0x6000 && a < 0x8000) { at_bwram(); bwram[a & 0x1FFF] = v; }
    else if (a >= 0x2200 && a < 0x2300) set_register(a, v);
}

/* ---- processor ---- */
#define R sa1
#define RD(a) (cycles += 2, sa1_read(a))
#define WR(a, v) (cycles += 2, sa1_write(a, v))
#define IDLE() (cycles += 2)
/* the ROM is read two bytes at a time, from even addresses */
static inline int in_rom(void) { return sa1.pb >= 0xC0 || (sa1.pc >= 0x8000 && !(sa1.pb & 0x40)); }
#define JUMPED() do { if (in_rom()) { cycles += 2; at_rom(); } } while (0)
#define BRANCHED() do { if ((sa1.pc & 1) && in_rom()) cycles += 2; } while (0)
#define OP                              /* the recompiled code uses them, too */
#include "cpu65816.inc"

/* the last instructions, for crash reports */
static struct { uint32_t pc; uint16_t a, x, y, s; } trail[64];
static uint8_t trail_at;

void fatal(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "fatal: ");
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fprintf(stderr, "\n  frame %ld line %d\n", frame_no, scan_line());
    fprintf(stderr, "  SA-1  %02X:%04X A=%04X X=%04X Y=%04X S=%04X D=%04X DB=%02X P=%02X\n", sa1.pb, sa1.pc, sa1.a, sa1.x, sa1.y, sa1.s, sa1.d, sa1.db, get_p());
    fprintf(stderr, "  S-CPU %02X:%04X A=%04X X=%04X Y=%04X S=%04X D=%04X DB=%02X M%dX%d\n", scpu.pb, scpu.pc, scpu.a, scpu.x, scpu.y, scpu.s, scpu.d, scpu.db, scpu.fm, scpu.fx);
    if (verbose)
        for (int i = 0; i < 64; i++) {
            int k = (trail_at + i) & 63;
            fprintf(stderr, "%s%06X A%04X X%04X Y%04X S%04X", i % 4 ? "  " : "\n  ", trail[k].pc, trail[k].a, trail[k].x, trail[k].y, trail[k].s);
        }
    fputc('\n', stderr);
    runtime_shutdown();
    va_start(ap, fmt);
    show_fatal(fmt, ap);
    va_end(ap);
    exit(1);
}

static void remember(uint32_t pc) {
    trail[trail_at].pc = pc;
    trail[trail_at].a = R.a; trail[trail_at].x = R.x; trail[trail_at].y = R.y; trail[trail_at].s = R.s;
    trail_at = (trail_at + 1) & 63;
}

void sa1_step(void) {
    if (!sa1_peek(PC24)) fatal("the game ran into something that is not code");     /* BRK: it has none */
    remember(PC24);
    step();
}

/* a byte of code, without taking time */
uint8_t sa1_peek(uint32_t a) {
    if (a >= 0xC00000 || ((a & 0x8000) && !(a & 0x400000))) return rom[rom_offset(a)];
    uint16_t o = a;
    return a & 0x400000 ? bwram[a % BWRAM_SIZE] : o >= 0x6000 ? bwram[o & 0x1FFF] : iram[o & 0x7FF];
}

/* Begins a recompiled instruction: fetches its bytes. Leaves R.pc behind it. */
void insn(uint32_t pc, int size) {
    if (cycles >= next_event) sync(pc);
    remember(pc);
    recompiled++;
    R.pb = pc >> 16;
    R.pc = pc + size;
    cycles += size * 2;
    bus_wait[AT_ROM] += size * bus_share[AT_ROM];       /* at_rom() for each byte */
    cycles += (bus_wait[AT_ROM] >> 8) * 2;
    bus_wait[AT_ROM] &= 255;
}

static int restarted;
static int idle(void) { return (io.ccnt & 0x60) || R.stopped || (R.waiting && !(io.to_sa1 & io.cie & 0xF0)); }
static void begin_nmi(void) { io.to_sa1 &= ~0x10; interrupt(io.nmi_at); }
static void begin_irq(void) { interrupt(io.irq_at); }

/* everything else catches up; pc: the instruction that comes next */
void sync(uint32_t pc) {
    R.pb = pc >> 16;
    R.pc = pc;
    for (;;) {
        scpu_run(cycles);
        if (boundary_pending) { boundary_pending = 0; frame_boundary(); }
        next_event = cycles + QUANTUM;
        if (restarted) { restarted = 0; longjmp(top_jmp, 1); }
        if (!idle()) break;
        cycles = next_event;
    }
    R.waiting = 0;
    if (io.to_sa1 & io.cie & 0x10) native_interrupt(pc, begin_nmi);
    else if ((io.to_sa1 & io.cie & 0xE0) && !R.fi) native_interrupt(pc, begin_irq);
}

void sa1_reset(void) {
    memset(&io, 0, sizeof io);
    memset(&sa1, 0, sizeof sa1);
    memset(iram, 0, sizeof iram);
    io.ccnt = 0x20;
    for (int i = 0; i < 4; i++) io.blocks[i] = i;
    memset(bus_wait, 0, sizeof bus_wait);
    cycles = next_event = 0;
}

size_t sa1_state(uint8_t *buf, int save) {
    size_t o = 0;
    STATE_FIELD(buf, o, save, sa1);
    STATE_FIELD(buf, o, save, iram);
    STATE_FIELD(buf, o, save, bwram);
    STATE_FIELD(buf, o, save, cycles);
    STATE_FIELD(buf, o, save, io);
    STATE_FIELD(buf, o, save, bus_wait);
    if (buf && !save) next_event = 0;
    return o;
}
