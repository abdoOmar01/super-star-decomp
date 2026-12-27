/* The processor of the console: memory, DMA, the timing of picture lines, and
 * the interpreter that runs its code. Between two calls of scpu_run() all of it
 * is in variables, nothing on the C stack. */
#include <string.h>
#include "snes.h"
#include "runtime.h"
#include "wide.h"

regs_t scpu;
uint8_t wram[WRAM_SIZE];

#define LINE_CLOCKS 1364
#define LINES 262
#define H_BLANK 1104
#define VBLANK_LINE (PIC_H + 1)
#define NEVER UINT64_MAX

FILE *scpu_trace;
static uint64_t clk;                    /* master clocks */
int bus_share[4];                       /* of the time since the last call: this side was at ROM, IRAM, BW-RAM, in 1/256 */
static int bus_clocks[4], bus_at = AT_OTHER;
static uint64_t event_at;               /* the next of these: */
static struct {
    uint64_t line_start, irq_at, pads_ready;
    int line, in_hblank;
    uint8_t nmi_flag, nmi_pending, irq_flag;    /* $4210, $4211 */
    uint8_t nmitimen, wrio, hdma_on, fast_rom;
    uint16_t h_time, v_time;
    uint8_t factor, wram_page;
    uint16_t dividend, quotient, product;       /* product: also the rest of a division */
    uint32_t wram_port;
    uint16_t pads[2];                   /* as read at the beginning of the vertical blank */
    uint8_t strobe, shifted[2];         /* $4016, $4017 */
    uint8_t bus;                        /* the last value on it, for addresses where nothing is */
} io;
typedef struct {
    uint8_t mode, port, bank, bank_2, lines, unused;
    uint16_t address, count, table;     /* count: also the address of an indirect HDMA */
    uint8_t active, transfers;
} dma_t;
static dma_t dma[8];
static struct { uint64_t clocks; int lines, loading, recent; } held;        /* the picture's end, see hold() */

uint64_t scpu_time(void) { return clk; }
int scan_line(void) { return io.line; }
int scan_dot(void) { return (int)(clk - io.line_start) / 4; }

/* ---- memory ---- */
static uint8_t dma_register(uint16_t a) {
    const dma_t *d = &dma[a >> 4 & 7];
    switch (a & 15) {
    case 0: return d->mode;
    case 1: return d->port;
    case 2: return d->address;
    case 3: return d->address >> 8;
    case 4: return d->bank;
    case 5: return d->count;
    case 6: return d->count >> 8;
    case 7: return d->bank_2;
    case 8: return d->table;
    case 9: return d->table >> 8;
    case 10: return d->lines;
    case 11: case 15: return d->unused;
    }
    return io.bus;
}
static void set_dma_register(uint16_t a, uint8_t v) {
    dma_t *d = &dma[a >> 4 & 7];
    switch (a & 15) {
    case 0: d->mode = v; break;
    case 1: d->port = v; break;
    case 2: d->address = (d->address & 0xFF00) | v; break;
    case 3: d->address = (d->address & 0xFF) | v << 8; break;
    case 4: d->bank = v; break;
    case 5: d->count = (d->count & 0xFF00) | v; break;
    case 6: d->count = (d->count & 0xFF) | v << 8; break;
    case 7: d->bank_2 = v; break;
    case 8: d->table = (d->table & 0xFF00) | v; break;
    case 9: d->table = (d->table & 0xFF) | v << 8; break;
    case 10: d->lines = v; break;
    case 11: case 15: d->unused = v; break;
    }
}

static void find_event(void) {
    event_at = io.line_start + (io.in_hblank ? LINE_CLOCKS : H_BLANK);
    if (io.irq_at < event_at) event_at = io.irq_at;
}

/* when the H/V timer strikes in this line, if it still will */
static void set_timer(void) {
    int mode = io.nmitimen >> 4 & 3;
    io.irq_at = NEVER;
    if (mode && (mode == 1 || io.line == io.v_time)) {
        uint64_t t = io.line_start + (mode == 2 ? 10 : io.h_time * 4 + 14);
        if (t >= clk && io.h_time < 340) io.irq_at = t;
    }
    find_event();
}

static uint8_t register_read(uint16_t a) {
    uint8_t v;
    switch (a) {
    case 0x4016: case 0x4017: {
        int n = a & 1;
        v = io.shifted[n] < 12 ? pad_state[n] >> io.shifted[n] & 1 : io.shifted[n] < 16 ? 0 : 1;
        if (!io.strobe && io.shifted[n] < 16) io.shifted[n]++;
        return v | (n ? 0x1C : 0);
    }
    case 0x4210: v = io.nmi_flag << 7 | 2; io.nmi_flag = 0; return v;
    case 0x4211: v = io.irq_flag << 7; io.irq_flag = 0; return v;
    case 0x4212: {
        int dot = scan_dot();
        return (io.line >= VBLANK_LINE) << 7 | (dot < 1 || dot >= 274) << 6 | (clk < io.pads_ready);
    }
    case 0x4213: return io.wrio;
    case 0x4214: return io.quotient;
    case 0x4215: return io.quotient >> 8;
    case 0x4216: return io.product;
    case 0x4217: return io.product >> 8;
    case 0x4218: case 0x4219: case 0x421A: case 0x421B: {
        /* the first button that arrives is the highest bit */
        uint16_t p = io.pads[a >> 1 & 1], w = 0;
        for (int i = 0; i < 12; i++) w |= (p >> i & 1) << (15 - i);
        return a & 1 ? w >> 8 : w;
    }
    case 0x421C: case 0x421D: case 0x421E: case 0x421F: return 0;
    }
    return a >= 0x4300 && a < 0x4380 ? dma_register(a) : io.bus;
}

static uint8_t b_bus_read(uint8_t a) {
    if (a < 0x40) return ppu_read(a);
    if (a < 0x80) { apu_catchup(clk - held.clocks); return apu_read(a); }
    if (a == 0x80) { uint8_t v = wram[io.wram_port]; io.wram_port = (io.wram_port + 1) & 0x1FFFF; return v; }
    return io.bus;
}
static void b_bus_write(uint8_t a, uint8_t v) {
    if (a < 0x40) ppu_write(a, v);
    else if (a < 0x80) {
        apu_catchup(clk - held.clocks);
        if (held.recent) apu_let_read(a, clk - held.clocks);
        apu_write(a, v);
    }
    else switch (a) {
    case 0x80: wram[io.wram_port] = v; io.wram_port = (io.wram_port + 1) & 0x1FFFF; break;
    case 0x81: io.wram_port = (io.wram_port & 0x1FF00) | v; break;
    case 0x82: io.wram_port = (io.wram_port & 0x100FF) | v << 8; break;
    case 0x83: io.wram_port = (io.wram_port & 0xFFFF) | (v & 1) << 16; break;
    }
}

uint8_t scpu_read(uint32_t address) {
    uint8_t b = address >> 16;
    uint16_t a = address;
    if (b == 0x7E || b == 0x7F) return wram[address & 0x1FFFF];
    if (b >= 0xC0) return rom[rom_offset(address)];
    if (b & 0x40) return b < 0x60 ? bwram[address % BWRAM_SIZE] : io.bus;
    if (a >= 0x8000) return rom[rom_offset(address)];
    if (a < 0x2000) return wram[a];
    if (a < 0x2200) return a >= 0x2100 ? b_bus_read(a) : io.bus;
    if (a < 0x2400) return sa1_register_for_scpu(a);
    if (a >= 0x3000 && a < 0x3800) return iram[a & 0x7FF];
    if (a >= 0x4000 && a < 0x4400) return register_read(a);
    if (a >= 0x6000) return bwram[a & 0x1FFF];
    return io.bus;
}

static void run_dma(uint8_t channels);

void scpu_write(uint32_t address, uint8_t v) {
    uint8_t b = address >> 16;
    uint16_t a = address;
    if (b == 0x7E || b == 0x7F) { wram[address & 0x1FFFF] = v; return; }
    if (b & 0x40) { if (b < 0x60) bwram[address % BWRAM_SIZE] = v; return; }
    if (a >= 0x8000) return;
    if (a < 0x2000) { wram[a] = v; return; }
    if (a >= 0x6000) { bwram[a & 0x1FFF] = v; return; }
    if (a >= 0x3000 && a < 0x3800) { iram[a & 0x7FF] = v; return; }
    if (a >= 0x2100 && a < 0x2200) { b_bus_write(a, v); return; }
    if (a >= 0x2200 && a < 0x2300) { sa1_set_register_from_scpu(a, v); return; }
    if (a >= 0x4300 && a < 0x4380) { set_dma_register(a, v); return; }
    switch (a) {
    case 0x4016:
        io.strobe = v & 1;
        if (io.strobe) io.shifted[0] = io.shifted[1] = 0;
        break;
    case 0x4200:
        if ((v & 0x80) && !(io.nmitimen & 0x80) && io.nmi_flag) io.nmi_pending = 1;
        io.nmitimen = v;
        if (!(v & 0x30)) io.irq_flag = 0;
        set_timer();
        break;
    case 0x4201: io.wrio = v; break;
    case 0x4202: io.factor = v; break;
    case 0x4203: io.product = io.factor * v; io.quotient = v; break;
    case 0x4204: io.dividend = (io.dividend & 0xFF00) | v; break;
    case 0x4205: io.dividend = (io.dividend & 0xFF) | v << 8; break;
    case 0x4206:
        io.quotient = v ? io.dividend / v : 0xFFFF;
        io.product = v ? io.dividend % v : io.dividend;
        break;
    case 0x4207: io.h_time = (io.h_time & 0x100) | v; set_timer(); break;
    case 0x4208: io.h_time = (io.h_time & 0xFF) | (v & 1) << 8; set_timer(); break;
    case 0x4209: io.v_time = (io.v_time & 0x100) | v; set_timer(); break;
    case 0x420A: io.v_time = (io.v_time & 0xFF) | (v & 1) << 8; set_timer(); break;
    case 0x420B: run_dma(v); break;
    case 0x420C: io.hdma_on = v; break;
    case 0x420D: io.fast_rom = v & 1; break;
    }
}

/* ---- time ---- */
static void hdma_begin(void);
static void hdma_line(void);

/* On the console the old picture stays when the game has not finished a new one in time. Here the
 * end of the picture waits for it instead, while both processors go on and all else stands still.
 * When even that does not help, it is loading, and gets no more time until it has a picture again. */
#define MOST_HELD (2 * LINES)
int steady;
/* 1 there is a new one ($309F, as the game's own handler looks at it), 0 it is late, 2 there is none, but the
 * game waits for the end of the old one ($3010), for example to copy graphics */

int picture_state(void) { return iram[0x9F] ? 1 : iram[0x10] ? 0 : 2; }

static int hold(void) {
    if (!steady || !(io.nmitimen & 0x80)) return 0;
    if (picture_state() == 1) held.loading = 0;
    if (picture_state() || held.loading || (iram[0x5F] & 0x80)) return 0;  /* or dark */
    if (held.lines == MOST_HELD) { held.loading = 1; return 0; }
    return 1;
}

static void events(void) {
    while (clk >= event_at) {
        if (io.irq_at <= event_at) {
            io.irq_flag = 1;
            io.irq_at = NEVER;
        } else if (!io.in_hblank) {
            io.in_hblank = 1;
            if (io.line >= 1 && io.line <= PIC_H && !held.lines) ppu_draw_line(io.line - 1);
            if (io.line <= PIC_H && !held.lines) hdma_line();
            clk += 40;                          /* the memory is refreshed */
        } else {
            io.in_hblank = 0;
            io.line_start += LINE_CLOCKS;
            if (io.line == VBLANK_LINE - 1 && hold()) {
                held.lines++;
                held.recent = 3;
                held.clocks += LINE_CLOCKS;
                find_event();
                continue;
            }
            held.lines = 0;
            if (++io.line == LINES) {
                io.line = 0;
                io.nmi_flag = 0;
                hdma_begin();
            }
            if (io.line == VBLANK_LINE) {
                ppu_vblank();
                apu_catchup(clk - held.clocks);
                if (held.recent) held.recent--;
                frame_complete();               /* and new buttons */
                io.nmi_flag = 1;
                if (io.nmitimen & 0x80) io.nmi_pending = 1;
                if (io.nmitimen & 1) {
                    io.pads[0] = pad_state[0];
                    io.pads[1] = pad_state[1];
                    io.pads_ready = clk + 4224;
                    io.shifted[0] = io.shifted[1] = 16;
                }
            }
            uint64_t now = clk;
            clk = io.line_start;                /* (it may be a little later already) */
            set_timer();
            clk = now;
        }
        find_event();
    }
}
static inline void tick(int n) {
    clk += n;
    bus_clocks[bus_at] += n;
    if (clk >= event_at) events();
}

/* which of the memories that both processors use; it counts as in use until the next access */
static inline int memory_at(uint32_t address) {
    uint16_t a = address;
    if (address >= 0xC00000) return AT_ROM;
    if (address & 0x400000) return address < 0x600000 ? AT_BWRAM : AT_OTHER;
    if (a >= 0x8000) return AT_ROM;
    if (a >= 0x6000) return AT_BWRAM;
    return a >= 0x3000 && a < 0x3800 ? AT_IRAM : AT_OTHER;
}

static inline int speed(uint32_t address) {
    uint16_t a = address;
    if (address & 0x400000) return address >= 0xC00000 && io.fast_rom ? 6 : 8;
    if (a >= 0x8000) return (address & 0x800000) && io.fast_rom ? 6 : 8;
    if (a < 0x2000 || a >= 0x6000) return 8;
    return a >= 0x4000 && a < 0x4200 ? 12 : 6;
}

/* ---- DMA ---- */

static const uint8_t dma_ports[8][4] = {{0, 0, 0, 0}, {0, 1, 0, 1}, {0, 0, 0, 0}, {0, 0, 1, 1}, {0, 1, 2, 3}, {0, 1, 0, 1}, {0, 0, 0, 0}, {0, 0, 1, 1}};
static const uint8_t dma_units[8] = {1, 2, 2, 4, 4, 4, 2, 4};

static void run_dma(uint8_t channels) {
    if (!channels) return;
    tick(16);
    for (int c = 0; c < 8; c++) {
        if (!(channels >> c & 1)) continue;
        dma_t *d = &dma[c];
        int step = d->mode & 8 ? 0 : d->mode & 0x10 ? -1 : 1, n = 0;
        tick(8);
        do {
            uint32_t a = (uint32_t)d->bank << 16 | d->address;
            uint8_t port = d->port + dma_ports[d->mode & 7][n++ & 3];
            bus_at = memory_at(a);
            tick(8);
            if (d->mode & 0x80) scpu_write(a, b_bus_read(port));
            else b_bus_write(port, scpu_read(a));
            d->address += step;
        } while (--d->count);
        if (d->port == 4 && !(d->mode & 0x80)) wide_new_picture();
    }
}

static uint8_t hdma_byte(dma_t *d) { clk += 8; return scpu_read((uint32_t)d->bank << 16 | d->table++); }

static void hdma_entry(dma_t *d) {
    d->lines = hdma_byte(d);
    if (!d->lines) d->active = 0;
    if (d->mode & 0x40) { d->count = hdma_byte(d); d->count |= hdma_byte(d) << 8; }
    d->transfers = 1;
}

static void hdma_begin(void) {
    for (int c = 0; c < 8; c++) {
        dma_t *d = &dma[c];
        d->active = io.hdma_on >> c & 1;
        if (!d->active) continue;
        d->table = d->address;
        hdma_entry(d);
    }
}

static void hdma_line(void) {
    if (!io.hdma_on) return;
    clk += 18;
    for (int c = 0; c < 8; c++) {
        dma_t *d = &dma[c];
        if (!(io.hdma_on >> c & 1) || !d->active) continue;
        clk += 8;
        if (d->transfers)
            for (int i = 0; i < dma_units[d->mode & 7]; i++) {
                uint32_t a = d->mode & 0x40 ? (uint32_t)d->bank_2 << 16 | d->count++ : (uint32_t)d->bank << 16 | d->table++;
                uint8_t port = d->port + dma_ports[d->mode & 7][i];
                clk += 8;
                if (d->mode & 0x80) scpu_write(a, b_bus_read(port));
                else b_bus_write(port, scpu_read(a));
            }
        d->lines--;
        d->transfers = d->lines >> 7;
        if (!(d->lines & 0x7F)) hdma_entry(d);
    }
}

/* ---- processor ---- */
static inline uint8_t timed_read(uint32_t a) {
    bus_at = memory_at(a);
    tick(speed(a));
    return io.bus = scpu_read(a);
}
static inline void timed_write(uint32_t a, uint8_t v) { bus_at = memory_at(a); tick(speed(a)); io.bus = v; scpu_write(a, v); }
#define R scpu
#define RD(a) timed_read(a)
#define WR(a, v) timed_write(a, v)
#define IDLE() tick(6)
#define JUMPED()
#define BRANCHED()
#define OP static inline
#include "cpu65816.inc"

static void take_interrupt(int nmi) {
    uint16_t handler;
    if (!scpu_vector(nmi, &handler)) handler = rd16_0(R.e ? (nmi ? 0xFFFA : 0xFFFE) : (nmi ? 0xFFEA : 0xFFEE));
    interrupt(handler);
}

void scpu_run(uint64_t until) {
    if (clk >= until) return;                   /* a long DMA went ahead: what was true for it still is */
    uint64_t from = clk;
    memset(bus_clocks, 0, sizeof bus_clocks);
    while (clk < until) {
        int irq = io.irq_flag || sa1_interrupts_scpu();
        if (R.stopped) fatal("the main processor stopped at %02X:%04X", R.pb, R.pc);
        if (io.nmi_pending) { io.nmi_pending = 0; take_interrupt(1); }
        else if (irq && !R.fi) take_interrupt(0);
        else if (R.waiting && !irq) { uint64_t t = event_at < until ? event_at : until; tick((int)(t - clk)); }
        else {
            R.waiting = 0;
            if (scpu_trace) fprintf(scpu_trace, "%ld %llu %02X%04X A%04X X%04X Y%04X M%dX%d\n", frame_no, (unsigned long long)clk, R.pb, R.pc, R.a, R.x, R.y, R.fm, R.fx);
            step();
        }
    }
    for (int i = 0; i < 4; i++) bus_share[i] = (int)((uint64_t)bus_clocks[i] * 256 / (clk - from));
}

void scpu_reset(void) {
    memset(&io, 0, sizeof io);
    memset(&held, 0, sizeof held);
    memset(dma, 0xFF, sizeof dma);
    for (int c = 0; c < 8; c++) dma[c].active = dma[c].transfers = 0;
    memset(wram, 0, sizeof wram);
    memset(&R, 0, sizeof R);
    clk = 0;
    memset(bus_share, 0, sizeof bus_share);
    bus_at = AT_OTHER;
    io.irq_at = NEVER;
    io.wrio = 0xFF;
    find_event();
    R.e = R.fi = R.fm = R.fx = 1;
    R.s = 0x1FF;
    R.pc = rom[0x7FFC] | rom[0x7FFD] << 8;
}

size_t held_state(uint8_t *buf, int save) {
    size_t o = 0;
    STATE_FIELD(buf, o, save, held);
    STATE_FIELD(buf, o, save, apu_unread);
    return o;
}

size_t scpu_state(uint8_t *buf, int save) {
    size_t o = 0;
    STATE_FIELD(buf, o, save, scpu);
    STATE_FIELD(buf, o, save, wram);
    STATE_FIELD(buf, o, save, clk);
    STATE_FIELD(buf, o, save, io);
    STATE_FIELD(buf, o, save, dma);
    STATE_FIELD(buf, o, save, bus_share);
    STATE_FIELD(buf, o, save, bus_at);
    if (buf && !save) find_event();
    return o;
}
