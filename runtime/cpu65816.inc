/* The 65816, one instruction at a time.
 *
 * Included by scpu.c, sa1.c and cputest.c, which define before:
 *   OP           "static inline", or nothing in sa1.c: the recompiled code calls these functions, too (native.h)
 *   R            the regs_t
 *   RD(a)        read a byte, taking its time
 *   WR(a, v)     write one
 *   IDLE()       a cycle without memory access
 *   JUMPED()     after a jump, call or return; BRANCHED() after a branch: the SA-1 needs longer for some
 * The order and number of accesses are those of the real processor (native
 * mode; emulation mode is only there for the first instructions after a reset).
 */
static uint32_t ea;             /* address of the operand */
static int ea_bank0;            /* its second byte stays in bank 0 */

static inline uint8_t fetch8(void) { uint8_t v = RD((uint32_t)R.pb << 16 | R.pc); R.pc++; return v; }
static inline uint16_t fetch16(void) { uint8_t lo = fetch8(); return lo | fetch8() << 8; }
static inline uint32_t fetch24(void) { uint16_t lo = fetch16(); return lo | (uint32_t)fetch8() << 16; }
OP uint16_t rd16_0(uint16_t a) { uint8_t lo = RD(a); return lo | RD((uint16_t)(a + 1)) << 8; }
static inline uint32_t second(void) { return ea_bank0 ? (uint16_t)(ea + 1) : (ea + 1) & 0xFFFFFF; }

OP uint8_t get_p(void) {
    return R.fn << 7 | R.fv << 6 | R.fm << 5 | R.fx << 4 | R.fd << 3 | R.fi << 2 | R.fz << 1 | R.fc;
}
OP void set_p(uint8_t p) {
    R.fn = p >> 7; R.fv = p >> 6 & 1; R.fm = p >> 5 & 1; R.fx = p >> 4 & 1;
    R.fd = p >> 3 & 1; R.fi = p >> 2 & 1; R.fz = p >> 1 & 1; R.fc = p & 1;
    if (R.e) R.fm = R.fx = 1;
    if (R.fx) { R.x &= 0xFF; R.y &= 0xFF; }
}
static inline void nz8(uint8_t v) { R.fz = !v; R.fn = v >> 7; }
static inline void nz16(uint16_t v) { R.fz = !v; R.fn = v >> 15; }

OP void push8(uint8_t v) { WR(R.s, v); R.s--; if (R.e) R.s = 0x100 | (R.s & 0xFF); }
OP uint8_t pull8(void) { R.s++; if (R.e) R.s = 0x100 | (R.s & 0xFF); return RD(R.s); }
OP void push16(uint16_t v) { push8(v >> 8); push8(v); }
OP uint16_t pull16(void) { uint8_t lo = pull8(); return lo | pull8() << 8; }

/* ---- addressing ---- */
OP uint16_t direct(uint8_t o) {
    if (R.d & 0xFF) IDLE();
    return R.d + o;
}
static inline void at0(uint16_t a) { ea = a; ea_bank0 = 1; }
static inline void at(uint32_t a) { ea = a & 0xFFFFFF; ea_bank0 = 0; }
static inline void indexed(uint16_t base, uint16_t i, int write) {
    if (write || !R.fx || (base & 0xFF00) != ((base + i) & 0xFF00)) IDLE();
    at(((uint32_t)R.db << 16 | base) + i);
}
OP void m_dp(uint8_t o) { at0(direct(o)); }
OP void m_dpx(uint8_t o) { uint16_t a = direct(o); IDLE(); at0(a + R.x); }
OP void m_dpy(uint8_t o) { uint16_t a = direct(o); IDLE(); at0(a + R.y); }
OP void m_ind(uint8_t o) { uint16_t p = rd16_0(direct(o)); at((uint32_t)R.db << 16 | p); }
OP void m_indx(uint8_t o) { uint16_t a = direct(o); IDLE(); uint16_t p = rd16_0(a + R.x); at((uint32_t)R.db << 16 | p); }
OP void m_indy(uint8_t o, int write) { uint16_t p = rd16_0(direct(o)); indexed(p, R.y, write); }
static inline uint32_t long_pointer(uint8_t o) { uint16_t a = direct(o), lo = rd16_0(a); return lo | (uint32_t)RD((uint16_t)(a + 2)) << 16; }
OP void m_indl(uint8_t o) { at(long_pointer(o)); }
OP void m_indly(uint8_t o) { at(long_pointer(o) + R.y); }
OP void m_abs(uint16_t o) { at((uint32_t)R.db << 16 | o); }
OP void m_absx(uint16_t o, int write) { indexed(o, R.x, write); }
OP void m_absy(uint16_t o, int write) { indexed(o, R.y, write); }
OP void m_long(uint32_t o) { at(o); }
OP void m_longx(uint32_t o) { at(o + R.x); }
OP void m_sr(uint8_t o) { IDLE(); at0(R.s + o); }
OP void m_sry(uint8_t o) { IDLE(); uint16_t p = rd16_0(R.s + o); IDLE(); at(((uint32_t)R.db << 16 | p) + R.y); }

OP uint16_t load(int narrow) { uint16_t v = RD(ea); return narrow ? v : v | RD(second()) << 8; }
OP void store(uint16_t v, int narrow) { WR(ea, v); if (!narrow) WR(second(), v >> 8); }

/* ---- arithmetic ---- */
OP void set_a(uint16_t v) {
    if (R.fm) { R.a = (R.a & 0xFF00) | (v & 0xFF); nz8(v); }
    else { R.a = v; nz16(v); }
}
OP void op_adc(uint16_t v) {
    int a, r;
    if (R.fm) {
        a = R.a & 0xFF; v &= 0xFF;
        if (R.fd) {
            r = (a & 0xF) + (v & 0xF) + R.fc;
            if (r > 9) r += 6;
            r = (a & 0xF0) + (v & 0xF0) + (r > 0xF ? 0x10 : 0) + (r & 0xF);
        } else r = a + v + R.fc;
        R.fv = (~(a ^ v) & (a ^ r) & 0x80) != 0;
        if (R.fd && r > 0x9F) r += 0x60;
        R.fc = r > 0xFF;
    } else {
        a = R.a;
        if (R.fd) {
            r = (a & 0xF) + (v & 0xF) + R.fc;
            if (r > 9) r += 6;
            r = (a & 0xF0) + (v & 0xF0) + (r > 0xF ? 0x10 : 0) + (r & 0xF);
            if (r > 0x9F) r += 0x60;
            r = (a & 0xF00) + (v & 0xF00) + (r > 0xFF ? 0x100 : 0) + (r & 0xFF);
            if (r > 0x9FF) r += 0x600;
            r = (a & 0xF000) + (v & 0xF000) + (r > 0xFFF ? 0x1000 : 0) + (r & 0xFFF);
        } else r = a + v + R.fc;
        R.fv = (~(a ^ v) & (a ^ r) & 0x8000) != 0;
        if (R.fd && r > 0x9FFF) r += 0x6000;
        R.fc = r > 0xFFFF;
    }
    set_a(r);
}
OP void op_sbc(uint16_t v) {
    if (!R.fd) { op_adc(~v); return; }
    int a, r;
    if (R.fm) {
        a = R.a & 0xFF; v = ~v & 0xFF;
        r = (a & 0xF) + (v & 0xF) + R.fc;
        if (r <= 0xF) r -= 6;
        r = (a & 0xF0) + (v & 0xF0) + (r > 0xF ? 0x10 : 0) + (r & 0xF);
        R.fv = (~(a ^ v) & (a ^ r) & 0x80) != 0;
        if (r <= 0xFF) r -= 0x60;
        R.fc = r > 0xFF;
    } else {
        a = R.a; v = ~v;
        r = (a & 0xF) + (v & 0xF) + R.fc;
        if (r <= 0xF) r -= 6;
        r = (a & 0xF0) + (v & 0xF0) + (r > 0xF ? 0x10 : 0) + (r & 0xF);
        if (r <= 0xFF) r -= 0x60;
        r = (a & 0xF00) + (v & 0xF00) + (r > 0xFF ? 0x100 : 0) + (r & 0xFF);
        if (r <= 0xFFF) r -= 0x600;
        r = (a & 0xF000) + (v & 0xF000) + (r > 0xFFF ? 0x1000 : 0) + (r & 0xFFF);
        R.fv = (~(a ^ v) & (a ^ r) & 0x8000) != 0;
        if (r <= 0xFFFF) r -= 0x6000;
        R.fc = r > 0xFFFF;
    }
    set_a(r);
}
OP void op_ora(uint16_t v) { set_a(R.a | v); }
OP void op_and(uint16_t v) { set_a(R.a & v); }
OP void op_eor(uint16_t v) { set_a(R.a ^ v); }
OP void compare(uint16_t r, uint16_t v, int narrow) {
    if (narrow) { r &= 0xFF; v &= 0xFF; nz8(r - v); } else nz16(r - v);
    R.fc = r >= v;
}
OP void op_cmp(uint16_t v) { compare(R.a, v, R.fm); }
OP void op_bit(uint16_t v) {
    if (R.fm) { R.fz = !(R.a & v & 0xFF); R.fn = v >> 7 & 1; R.fv = v >> 6 & 1; }
    else { R.fz = !(R.a & v); R.fn = v >> 15; R.fv = v >> 14 & 1; }
}
OP void load_x(uint16_t v) { R.x = v; if (R.fx) nz8(v); else nz16(v); }
OP void load_y(uint16_t v) { R.y = v; if (R.fx) nz8(v); else nz16(v); }

OP uint16_t op_asl(uint16_t v) { if (R.fm) { R.fc = v >> 7 & 1; v = v << 1 & 0xFF; nz8(v); } else { R.fc = v >> 15; v <<= 1; nz16(v); } return v; }
OP uint16_t op_rol(uint16_t v) { int c = R.fc; if (R.fm) { R.fc = v >> 7 & 1; v = (v << 1 | c) & 0xFF; nz8(v); } else { R.fc = v >> 15; v = v << 1 | c; nz16(v); } return v; }
OP uint16_t op_lsr(uint16_t v) { R.fc = v & 1; if (R.fm) { v = (v & 0xFF) >> 1; nz8(v); } else { v >>= 1; nz16(v); } return v; }
OP uint16_t op_ror(uint16_t v) { int c = R.fc; R.fc = v & 1; if (R.fm) { v = (v & 0xFF) >> 1 | c << 7; nz8(v); } else { v = v >> 1 | c << 15; nz16(v); } return v; }
OP uint16_t op_inc(uint16_t v) { v++; if (R.fm) { v &= 0xFF; nz8(v); } else nz16(v); return v; }
OP uint16_t op_dec(uint16_t v) { v--; if (R.fm) { v &= 0xFF; nz8(v); } else nz16(v); return v; }
OP uint16_t op_tsb(uint16_t v) { R.fz = !(R.a & v & (R.fm ? 0xFF : 0xFFFF)); return v | R.a; }
OP uint16_t op_trb(uint16_t v) { R.fz = !(R.a & v & (R.fm ? 0xFF : 0xFFFF)); return v & ~R.a; }

/* read, a cycle for the work, write: the high byte first */
OP void modify(uint16_t (*fn)(uint16_t)) {
    uint16_t v = load(R.fm);
    IDLE();
    v = fn(v);
    if (!R.fm) WR(second(), v >> 8);
    WR(ea, v);
}
OP void on_a(uint16_t (*fn)(uint16_t)) {
    IDLE();
    uint16_t v = fn(R.a);
    R.a = R.fm ? (R.a & 0xFF00) | (v & 0xFF) : v;
}

/* ---- instructions without an address ---- */
OP void i_inx(void) { IDLE(); load_x(R.fx ? (R.x + 1) & 0xFF : R.x + 1); }
OP void i_dex(void) { IDLE(); load_x(R.fx ? (R.x - 1) & 0xFF : R.x - 1); }
OP void i_iny(void) { IDLE(); load_y(R.fx ? (R.y + 1) & 0xFF : R.y + 1); }
OP void i_dey(void) { IDLE(); load_y(R.fx ? (R.y - 1) & 0xFF : R.y - 1); }
OP void i_tax(void) { IDLE(); load_x(R.fx ? R.a & 0xFF : R.a); }
OP void i_tay(void) { IDLE(); load_y(R.fx ? R.a & 0xFF : R.a); }
OP void i_txa(void) { IDLE(); set_a(R.x); }
OP void i_tya(void) { IDLE(); set_a(R.y); }
OP void i_txy(void) { IDLE(); load_y(R.x); }
OP void i_tyx(void) { IDLE(); load_x(R.y); }
OP void i_tsx(void) { IDLE(); load_x(R.fx ? R.s & 0xFF : R.s); }
OP void i_txs(void) { IDLE(); R.s = R.e ? 0x100 | (R.x & 0xFF) : R.x; }
OP void i_tcd(void) { IDLE(); R.d = R.a; nz16(R.d); }
OP void i_tdc(void) { IDLE(); R.a = R.d; nz16(R.a); }
OP void i_tcs(void) { IDLE(); R.s = R.e ? 0x100 | (R.a & 0xFF) : R.a; }
OP void i_tsc(void) { IDLE(); R.a = R.s; nz16(R.a); }
OP void i_xba(void) { IDLE(); IDLE(); R.a = R.a << 8 | R.a >> 8; nz8(R.a); }
OP void i_pha(void) { IDLE(); if (R.fm) push8(R.a); else push16(R.a); }
OP void i_phx(void) { IDLE(); if (R.fx) push8(R.x); else push16(R.x); }
OP void i_phy(void) { IDLE(); if (R.fx) push8(R.y); else push16(R.y); }
OP void i_php(void) { IDLE(); push8(get_p()); }
OP void i_phb(void) { IDLE(); push8(R.db); }
OP void i_phk(void) { IDLE(); push8(R.pb); }
OP void i_phd(void) { IDLE(); push16(R.d); }
OP void i_pla(void) { IDLE(); IDLE(); set_a(R.fm ? pull8() : pull16()); }
OP void i_plx(void) { IDLE(); IDLE(); load_x(R.fx ? pull8() : pull16()); }
OP void i_ply(void) { IDLE(); IDLE(); load_y(R.fx ? pull8() : pull16()); }
OP void i_plp(void) { IDLE(); IDLE(); set_p(pull8()); }
OP void i_plb(void) { IDLE(); IDLE(); R.db = pull8(); nz8(R.db); }
OP void i_pld(void) { IDLE(); IDLE(); R.d = pull16(); nz16(R.d); }
OP void i_clc(void) { IDLE(); R.fc = 0; }
OP void i_sec(void) { IDLE(); R.fc = 1; }
OP void i_cli(void) { IDLE(); R.fi = 0; }
OP void i_sei(void) { IDLE(); R.fi = 1; }
OP void i_clv(void) { IDLE(); R.fv = 0; }
OP void i_cld(void) { IDLE(); R.fd = 0; }
OP void i_sed(void) { IDLE(); R.fd = 1; }
OP void i_nop(void) { IDLE(); }
OP void i_pea(uint16_t o) { push16(o); }
OP void i_pei(uint8_t o) { push16(rd16_0(direct(o))); }
OP void i_per(uint16_t o) { IDLE(); push16(R.pc + o); }
OP void i_rep(uint8_t v) { IDLE(); set_p(get_p() & ~v); }
OP void i_sep(uint8_t v) { IDLE(); set_p(get_p() | v); }
OP void i_bit(uint16_t v) { R.fz = !(R.a & v); }

/* ---- control flow ---- */
OP void take_branch(uint16_t target) {
    IDLE();
    if (R.e && (target & 0xFF00) != (R.pc & 0xFF00)) IDLE();
    R.pc = target;
    BRANCHED();
}
static inline void branch(int taken) {
    int8_t o = fetch8();
    if (taken) take_branch(R.pc + o);
}
/* one byte; R.pc is behind the instruction, and goes back to it until all are done */
OP void block_move(uint8_t to, uint8_t from, int step) {
    R.db = to;
    uint8_t v = RD((uint32_t)from << 16 | R.x);
    WR((uint32_t)to << 16 | R.y, v);
    IDLE();
    IDLE();
    R.x += step;
    R.y += step;
    if (R.fx) { R.x &= 0xFF; R.y &= 0xFF; }
    if (R.a--) R.pc -= 3;
}

OP void i_brl(uint16_t target) { IDLE(); R.pc = target; BRANCHED(); }
OP void i_jmp(uint16_t t) { R.pc = t; JUMPED(); }
OP void i_jml(uint32_t t) { R.pc = t; R.pb = t >> 16; JUMPED(); }
OP void i_jmp_ind(uint16_t p) { R.pc = rd16_0(p); JUMPED(); }
OP void i_jmp_table(uint16_t o) {
    uint16_t p = o + R.x;
    IDLE();
    uint8_t lo = RD((uint32_t)R.pb << 16 | p);
    R.pc = lo | RD((uint32_t)R.pb << 16 | (uint16_t)(p + 1)) << 8;
    JUMPED();
}
OP void i_jml_ind(uint16_t p) { uint16_t t = rd16_0(p); R.pb = RD((uint16_t)(p + 2)); R.pc = t; JUMPED(); }
OP void i_jsr(uint16_t t) { IDLE(); push16(R.pc - 1); R.pc = t; JUMPED(); }
/* the processor reads the last byte of these two only after pushing; that makes no difference to the SA-1 */
OP void i_jsl(uint32_t t) { push8(R.pb); IDLE(); push16(R.pc - 1); R.pb = t >> 16; R.pc = t; JUMPED(); }
OP void i_jsr_table(uint16_t o) {
    push16(R.pc - 1);
    uint16_t p = o + R.x;
    IDLE();
    uint8_t lo = RD((uint32_t)R.pb << 16 | p);
    R.pc = lo | RD((uint32_t)R.pb << 16 | (uint16_t)(p + 1)) << 8;
    JUMPED();
}
OP void i_rts(void) { IDLE(); IDLE(); R.pc = pull16() + 1; IDLE(); JUMPED(); }
OP void i_rtl(void) { IDLE(); IDLE(); R.pc = pull16() + 1; R.pb = pull8(); JUMPED(); }
OP void i_rti(void) { IDLE(); IDLE(); set_p(pull8()); R.pc = pull16(); if (!R.e) R.pb = pull8(); JUMPED(); }

/* vector: address of the handler */
static void interrupt(uint16_t handler) {
    R.waiting = 0;
    IDLE();
    IDLE();
    if (!R.e) push8(R.pb);
    push16(R.pc);
    push8(get_p());
    R.fi = 1;
    R.fd = 0;
    R.pb = 0;
    R.pc = handler;
}

static void step(void) {
    uint8_t op = fetch8();
    switch (op) {
#define ALU(base, fn) \
    case base + 0x09: { uint16_t v = R.fm ? fetch8() : fetch16(); fn(v); break; } \
    case base + 0x05: m_dp(fetch8()); fn(load(R.fm)); break; \
    case base + 0x15: m_dpx(fetch8()); fn(load(R.fm)); break; \
    case base + 0x12: m_ind(fetch8()); fn(load(R.fm)); break; \
    case base + 0x01: m_indx(fetch8()); fn(load(R.fm)); break; \
    case base + 0x11: m_indy(fetch8(), 0); fn(load(R.fm)); break; \
    case base + 0x07: m_indl(fetch8()); fn(load(R.fm)); break; \
    case base + 0x17: m_indly(fetch8()); fn(load(R.fm)); break; \
    case base + 0x0D: m_abs(fetch16()); fn(load(R.fm)); break; \
    case base + 0x1D: m_absx(fetch16(), 0); fn(load(R.fm)); break; \
    case base + 0x19: m_absy(fetch16(), 0); fn(load(R.fm)); break; \
    case base + 0x0F: m_long(fetch24()); fn(load(R.fm)); break; \
    case base + 0x1F: m_longx(fetch24()); fn(load(R.fm)); break; \
    case base + 0x03: m_sr(fetch8()); fn(load(R.fm)); break; \
    case base + 0x13: m_sry(fetch8()); fn(load(R.fm)); break;
    ALU(0x00, op_ora) ALU(0x20, op_and) ALU(0x40, op_eor) ALU(0x60, op_adc)
    ALU(0xA0, set_a) ALU(0xC0, op_cmp) ALU(0xE0, op_sbc)
#undef ALU
    /* STA */
    case 0x85: m_dp(fetch8()); store(R.a, R.fm); break;
    case 0x95: m_dpx(fetch8()); store(R.a, R.fm); break;
    case 0x92: m_ind(fetch8()); store(R.a, R.fm); break;
    case 0x81: m_indx(fetch8()); store(R.a, R.fm); break;
    case 0x91: m_indy(fetch8(), 1); store(R.a, R.fm); break;
    case 0x87: m_indl(fetch8()); store(R.a, R.fm); break;
    case 0x97: m_indly(fetch8()); store(R.a, R.fm); break;
    case 0x8D: m_abs(fetch16()); store(R.a, R.fm); break;
    case 0x9D: m_absx(fetch16(), 1); store(R.a, R.fm); break;
    case 0x99: m_absy(fetch16(), 1); store(R.a, R.fm); break;
    case 0x8F: m_long(fetch24()); store(R.a, R.fm); break;
    case 0x9F: m_longx(fetch24()); store(R.a, R.fm); break;
    case 0x83: m_sr(fetch8()); store(R.a, R.fm); break;
    case 0x93: m_sry(fetch8()); store(R.a, R.fm); break;
    /* STZ, STX, STY */
    case 0x64: m_dp(fetch8()); store(0, R.fm); break;
    case 0x74: m_dpx(fetch8()); store(0, R.fm); break;
    case 0x9C: m_abs(fetch16()); store(0, R.fm); break;
    case 0x9E: m_absx(fetch16(), 1); store(0, R.fm); break;
    case 0x86: m_dp(fetch8()); store(R.x, R.fx); break;
    case 0x96: m_dpy(fetch8()); store(R.x, R.fx); break;
    case 0x8E: m_abs(fetch16()); store(R.x, R.fx); break;
    case 0x84: m_dp(fetch8()); store(R.y, R.fx); break;
    case 0x94: m_dpx(fetch8()); store(R.y, R.fx); break;
    case 0x8C: m_abs(fetch16()); store(R.y, R.fx); break;
    /* LDX, LDY, CPX, CPY */
    case 0xA2: load_x(R.fx ? fetch8() : fetch16()); break;
    case 0xA6: m_dp(fetch8()); load_x(load(R.fx)); break;
    case 0xB6: m_dpy(fetch8()); load_x(load(R.fx)); break;
    case 0xAE: m_abs(fetch16()); load_x(load(R.fx)); break;
    case 0xBE: m_absy(fetch16(), 0); load_x(load(R.fx)); break;
    case 0xA0: load_y(R.fx ? fetch8() : fetch16()); break;
    case 0xA4: m_dp(fetch8()); load_y(load(R.fx)); break;
    case 0xB4: m_dpx(fetch8()); load_y(load(R.fx)); break;
    case 0xAC: m_abs(fetch16()); load_y(load(R.fx)); break;
    case 0xBC: m_absx(fetch16(), 0); load_y(load(R.fx)); break;
    case 0xE0: compare(R.x, R.fx ? fetch8() : fetch16(), R.fx); break;
    case 0xE4: m_dp(fetch8()); compare(R.x, load(R.fx), R.fx); break;
    case 0xEC: m_abs(fetch16()); compare(R.x, load(R.fx), R.fx); break;
    case 0xC0: compare(R.y, R.fx ? fetch8() : fetch16(), R.fx); break;
    case 0xC4: m_dp(fetch8()); compare(R.y, load(R.fx), R.fx); break;
    case 0xCC: m_abs(fetch16()); compare(R.y, load(R.fx), R.fx); break;
    /* BIT */
    case 0x89: i_bit(R.fm ? fetch8() : fetch16()); break;
    case 0x24: m_dp(fetch8()); op_bit(load(R.fm)); break;
    case 0x34: m_dpx(fetch8()); op_bit(load(R.fm)); break;
    case 0x2C: m_abs(fetch16()); op_bit(load(R.fm)); break;
    case 0x3C: m_absx(fetch16(), 0); op_bit(load(R.fm)); break;
    /* read, modify, write */
#define RMW(base, fn) \
    case base + 0x06: m_dp(fetch8()); modify(fn); break; \
    case base + 0x16: m_dpx(fetch8()); modify(fn); break; \
    case base + 0x0E: m_abs(fetch16()); modify(fn); break; \
    case base + 0x1E: m_absx(fetch16(), 1); modify(fn); break;
    RMW(0x00, op_asl) RMW(0x20, op_rol) RMW(0x40, op_lsr) RMW(0x60, op_ror) RMW(0xC0, op_dec) RMW(0xE0, op_inc)
#undef RMW
    case 0x04: m_dp(fetch8()); modify(op_tsb); break;
    case 0x0C: m_abs(fetch16()); modify(op_tsb); break;
    case 0x14: m_dp(fetch8()); modify(op_trb); break;
    case 0x1C: m_abs(fetch16()); modify(op_trb); break;
    case 0x0A: on_a(op_asl); break;
    case 0x2A: on_a(op_rol); break;
    case 0x4A: on_a(op_lsr); break;
    case 0x6A: on_a(op_ror); break;
    case 0x1A: on_a(op_inc); break;
    case 0x3A: on_a(op_dec); break;
    case 0xE8: i_inx(); break;
    case 0xCA: i_dex(); break;
    case 0xC8: i_iny(); break;
    case 0x88: i_dey(); break;
    /* transfers */
    case 0xAA: i_tax(); break;
    case 0xA8: i_tay(); break;
    case 0x8A: i_txa(); break;
    case 0x98: i_tya(); break;
    case 0x9B: i_txy(); break;
    case 0xBB: i_tyx(); break;
    case 0xBA: i_tsx(); break;
    case 0x9A: i_txs(); break;
    case 0x5B: i_tcd(); break;
    case 0x7B: i_tdc(); break;
    case 0x1B: i_tcs(); break;
    case 0x3B: i_tsc(); break;
    case 0xEB: i_xba(); break;
    /* stack */
    case 0x48: i_pha(); break;
    case 0xDA: i_phx(); break;
    case 0x5A: i_phy(); break;
    case 0x08: i_php(); break;
    case 0x8B: i_phb(); break;
    case 0x4B: i_phk(); break;
    case 0x0B: i_phd(); break;
    case 0x68: i_pla(); break;
    case 0xFA: i_plx(); break;
    case 0x7A: i_ply(); break;
    case 0x28: i_plp(); break;
    case 0xAB: i_plb(); break;
    case 0x2B: i_pld(); break;
    case 0xF4: i_pea(fetch16()); break;
    case 0xD4: i_pei(fetch8()); break;
    case 0x62: i_per(fetch16()); break;
    /* flags */
    case 0x18: i_clc(); break;
    case 0x38: i_sec(); break;
    case 0x58: i_cli(); break;
    case 0x78: i_sei(); break;
    case 0xB8: i_clv(); break;
    case 0xD8: i_cld(); break;
    case 0xF8: i_sed(); break;
    case 0xC2: i_rep(fetch8()); break;
    case 0xE2: i_sep(fetch8()); break;
    case 0xFB: {
        IDLE();
        uint8_t t = R.fc; R.fc = R.e; R.e = t;
        if (R.e) { R.s = 0x100 | (R.s & 0xFF); set_p(get_p() | 0x30); }
        break;
    }
    case 0xEA: i_nop(); break;
    case 0x42: fetch8(); break;
    /* branches and jumps */
    case 0x10: branch(!R.fn); break;
    case 0x30: branch(R.fn); break;
    case 0x50: branch(!R.fv); break;
    case 0x70: branch(R.fv); break;
    case 0x90: branch(!R.fc); break;
    case 0xB0: branch(R.fc); break;
    case 0xD0: branch(!R.fz); break;
    case 0xF0: branch(R.fz); break;
    case 0x80: branch(1); break;
    case 0x82: { uint16_t o = fetch16(); i_brl(R.pc + o); }; break;
    case 0x4C: i_jmp(fetch16()); break;
    case 0x5C: i_jml(fetch24()); break;
    case 0x6C: i_jmp_ind(fetch16()); break;
    case 0x7C: i_jmp_table(fetch16()); break;
    case 0xDC: i_jml_ind(fetch16()); break;
    case 0x20: i_jsr(fetch16()); break;
    case 0xFC: {
        uint8_t lo = fetch8();
        push16(R.pc);
        uint16_t p = (lo | fetch8() << 8) + R.x;
        IDLE();
        lo = RD((uint32_t)R.pb << 16 | p);
        R.pc = lo | RD((uint32_t)R.pb << 16 | (uint16_t)(p + 1)) << 8;
        JUMPED();
        break;
    }
    case 0x22: {
        uint16_t t = fetch16();
        push8(R.pb);
        IDLE();
        uint8_t b = fetch8();
        push16(R.pc - 1);
        R.pb = b;
        R.pc = t;
        JUMPED();
        break;
    }
    case 0x60: i_rts(); break;
    case 0x6B: i_rtl(); break;
    case 0x40: i_rti(); break;
    case 0x54: { uint8_t to = fetch8(); block_move(to, fetch8(), 1); break; }
    case 0x44: { uint8_t to = fetch8(); block_move(to, fetch8(), -1); break; }
    case 0xCB: IDLE(); IDLE(); R.waiting = 1; break;
    case 0xDB: IDLE(); IDLE(); R.stopped = 1; break;
    case 0x00: case 0x02: {
        fetch8();
        if (!R.e) push8(R.pb);
        push16(R.pc);
        push8(get_p());
        R.fi = 1; R.fd = 0; R.pb = 0;
        R.pc = rd16_0((R.e ? 0xFFF4 : 0xFFE4) + (op ? 0 : R.e ? 10 : 2));
        break;
    }
    }
}
