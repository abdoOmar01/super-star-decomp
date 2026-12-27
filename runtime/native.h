/* What the recompiled code of the SA-1 (gen/) is made of, see tools/recomp.py.
 *
 * Execution model
 * ---------------
 * Registers and memory are those of the interpreter (sa1, iram, bwram), and an
 * instruction is made of the same functions (cpu65816.inc). insn() begins each
 * one: it takes the time to fetch it and lets everything else catch up at the
 * same moments as in the interpreter. So both give the same to the clock.
 *
 * JSR and JSL are C calls. The real stack is always maintained, and a parallel
 * shadow stack records where every live C call returns to. RTS and RTL pull the
 * address from the real stack and
 *   - match the top of the shadow stack -> plain C return
 *   - match a deeper entry -> unwind: every frame above returns. The scripts of
 *     objects do that to wait: the routine they call keeps their return address
 *     and returns to the caller of the script
 *   - match nothing -> a jump
 * A match needs both the address and the stack pointer. Jumps that leave a
 * function set next_fn, which the nearest call runs (run_trampoline), so the
 * depth of the C stack is that of the real calls.
 *
 * Functions are found by address and by the widths of the registers. Code that
 * is not known runs in the interpreter until it comes to a known function.
 */
#ifndef SS_NATIVE_H
#define SS_NATIVE_H

#include "snes.h"

typedef void (*fn_t)(void);
typedef struct { uint32_t at; fn_t fn; } known_t;       /* address * 4 + M * 2 + X */
extern const known_t known_functions[];                 /* gen/dispatch.c, ends with fn = NULL */
typedef struct { uint32_t at; fn_t fn; } hook_t;
extern const hook_t hook_table[];                       /* C functions called before an instruction */

extern int ssp;
extern fn_t next_fn;                    /* a jump that is still to be done */

void insn(uint32_t pc, int size);
int enter(uint32_t ret, uint16_t s);
int returned(int level);
void returns(void);                     /* after RTS, RTL */
void dispatch(void);                    /* go on at sa1.pb:sa1.pc */
void run_trampoline(void);
void interp(void);

#define PC24 ((uint32_t)sa1.pb << 16 | sa1.pc)
#define JUMP_FN(f) do { next_fn = (f); return; } while (0)
#define JUMP() JUMP_FN(dispatch)
#define LEAVE(address) do { sa1.pb = (address) >> 16; sa1.pc = (uint16_t)(address); JUMP(); } while (0)      /* not recompiled there */
#define RETURN() do { returns(); return; } while (0)
/* the code that follows was decoded for these widths */
#define WIDTHS(m, x) do { if (sa1.fm != (m) || sa1.fx != (x)) JUMP(); } while (0)
#define CALL(jump, function) do {                       \
    uint32_t ret_ = PC24;                               \
    uint16_t s_ = sa1.s;                                \
    jump;                                               \
    int level_ = enter(ret_, s_);                       \
    function();                                         \
    if (!returned(level_)) return;                      \
} while (0)

/* ---- cpu65816.inc, as compiled in sa1.c ---- */
void m_dp(uint8_t o), m_dpx(uint8_t o), m_dpy(uint8_t o), m_ind(uint8_t o), m_indx(uint8_t o), m_indy(uint8_t o, int write);
void m_indl(uint8_t o), m_indly(uint8_t o), m_sr(uint8_t o), m_sry(uint8_t o);
void m_abs(uint16_t o), m_absx(uint16_t o, int write), m_absy(uint16_t o, int write), m_long(uint32_t o), m_longx(uint32_t o);
uint16_t load(int narrow);
void store(uint16_t v, int narrow);
void set_a(uint16_t v), load_x(uint16_t v), load_y(uint16_t v), compare(uint16_t r, uint16_t v, int narrow);
void op_adc(uint16_t v), op_sbc(uint16_t v), op_ora(uint16_t v), op_and(uint16_t v), op_eor(uint16_t v), op_cmp(uint16_t v), op_bit(uint16_t v);
uint16_t op_asl(uint16_t v), op_rol(uint16_t v), op_lsr(uint16_t v), op_ror(uint16_t v), op_inc(uint16_t v), op_dec(uint16_t v), op_tsb(uint16_t v), op_trb(uint16_t v);
void modify(uint16_t (*fn)(uint16_t)), on_a(uint16_t (*fn)(uint16_t));
void i_inx(void), i_dex(void), i_iny(void), i_dey(void), i_tax(void), i_tay(void), i_txa(void), i_tya(void), i_txy(void), i_tyx(void);
void i_tsx(void), i_txs(void), i_tcd(void), i_tdc(void), i_tcs(void), i_tsc(void), i_xba(void), i_nop(void);
void i_pha(void), i_phx(void), i_phy(void), i_php(void), i_phb(void), i_phk(void), i_phd(void);
void i_pla(void), i_plx(void), i_ply(void), i_plp(void), i_plb(void), i_pld(void);
void i_clc(void), i_sec(void), i_cli(void), i_sei(void), i_clv(void), i_cld(void), i_sed(void);
void i_pea(uint16_t o), i_pei(uint8_t o), i_per(uint16_t o), i_rep(uint8_t v), i_sep(uint8_t v), i_bit(uint16_t v);
void take_branch(uint16_t target), block_move(uint8_t to, uint8_t from, int step), i_brl(uint16_t target);
void i_jmp(uint16_t t), i_jml(uint32_t t), i_jmp_ind(uint16_t p), i_jmp_table(uint16_t o), i_jml_ind(uint16_t p);
void i_jsr(uint16_t t), i_jsl(uint32_t t), i_jsr_table(uint16_t o), i_rts(void), i_rtl(void), i_rti(void);

#endif
