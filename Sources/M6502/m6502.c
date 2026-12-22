/*
 * m6502.c - cycle-exact 2A03 interpreter (see include/m6502.h for the contract).
 *
 * Every bus cycle goes through rd()/wr() below, which count the cycle, call the
 * bus and then sample the interrupt lines. An instruction "polls" just before
 * its last bus cycle (rd_last/wr_last), so it acts on the state sampled at the
 * end of its second-to-last cycle. Dummy accesses are real reads and writes.
 */
#include "m6502.h"

#include <string.h>

#define VEC_NMI   0xFFFA
#define VEC_RESET 0xFFFC
#define VEC_IRQ   0xFFFE

/* Magic constants of the unstable ANE and LXA opcodes. LXA: blargg's
 * instr_test-v5, verified on consoles, needs 0xFF (A = X = operand). */
#define ANE_MAGIC 0xEE
#define LXA_MAGIC 0xFF

/* ------------------------------------------------------------- bus cycles */
/* Sampled at the end of every cycle: NMI edge detector, IRQ level. */
static inline void sample(M6502 *c) {
    if (c->nmi_line && !c->nmi_prev) c->nmi_pending = 1;
    c->nmi_prev = c->nmi_line;
    c->poll_nmi = c->nmi_pending;
    c->poll_irq = (uint8_t)(c->irq_line && !(c->p & M6502_I));
}

static inline uint8_t rd(M6502 *c, uint16_t a) {
    c->cycles++;
    uint8_t v = c->bus.read(c->bus.ctx, a);
    sample(c);
    return v;
}
static inline void wr(M6502 *c, uint16_t a, uint8_t v) {
    c->cycles++;
    c->bus.write(c->bus.ctx, a, v);
    sample(c);
}

/* The poll point. It only ever sets take_int: branches poll twice. */
static inline void poll(M6502 *c) {
    if (c->poll_nmi || c->poll_irq) c->take_int = 1;
}
static inline uint8_t rd_last(M6502 *c, uint16_t a) { poll(c); return rd(c, a); }
static inline void wr_last(M6502 *c, uint16_t a, uint8_t v) { poll(c); wr(c, a, v); }

static inline uint8_t fetch(M6502 *c) { return rd(c, c->pc++); }

/* ------------------------------------------------------------------ stack */
static inline uint16_t stack_addr(const M6502 *c) { return (uint16_t)(0x100 | c->s); }
static inline void push(M6502 *c, uint8_t v) { wr(c, stack_addr(c), v); c->s--; }
static inline uint8_t pull(M6502 *c) { c->s++; return rd(c, stack_addr(c)); }
static inline void set_p(M6502 *c, uint8_t v) { c->p = (uint8_t)((v & ~M6502_B) | M6502_U); }

/* -------------------------------------------------------- addressing modes
 * Each returns the effective address after the cycles that precede the data
 * access. The _r forms skip the fix-up read when no page is crossed; the _w
 * forms (stores and read-modify-write) always do it. */
static inline uint16_t a_imm(M6502 *c) { return c->pc++; }
static inline uint16_t a_zp(M6502 *c) { return fetch(c); }

static inline uint16_t zp_indexed(M6502 *c, uint8_t index) {
    uint8_t z = fetch(c);
    rd(c, z);
    return (uint8_t)(z + index);
}
static inline uint16_t a_zpx(M6502 *c) { return zp_indexed(c, c->x); }
static inline uint16_t a_zpy(M6502 *c) { return zp_indexed(c, c->y); }

static inline uint16_t a_abs(M6502 *c) {
    uint8_t lo = fetch(c);
    uint8_t hi = fetch(c);
    return (uint16_t)(lo | (hi << 8));
}

/* base + index: the first access uses the not yet carried high byte. */
static inline uint16_t indexed(M6502 *c, uint16_t base, uint8_t index, int always) {
    uint16_t ea = (uint16_t)(base + index);
    uint16_t wrong = (uint16_t)((base & 0xFF00) | (ea & 0x00FF));
    if (always || wrong != ea) rd(c, wrong);
    return ea;
}
static inline uint16_t a_abx_r(M6502 *c) { return indexed(c, a_abs(c), c->x, 0); }
static inline uint16_t a_abx_w(M6502 *c) { return indexed(c, a_abs(c), c->x, 1); }
static inline uint16_t a_aby_r(M6502 *c) { return indexed(c, a_abs(c), c->y, 0); }
static inline uint16_t a_aby_w(M6502 *c) { return indexed(c, a_abs(c), c->y, 1); }

/* 16-bit pointer in page zero (wraps inside the page). */
static inline uint16_t zp_pointer(M6502 *c, uint8_t z) {
    uint8_t lo = rd(c, z);
    uint8_t hi = rd(c, (uint8_t)(z + 1));
    return (uint16_t)(lo | (hi << 8));
}
static inline uint16_t a_izx(M6502 *c) { /* (zp,X) */
    uint8_t z = fetch(c);
    rd(c, z);
    return zp_pointer(c, (uint8_t)(z + c->x));
}
static inline uint16_t a_izy_r(M6502 *c) { return indexed(c, zp_pointer(c, fetch(c)), c->y, 0); }
static inline uint16_t a_izy_w(M6502 *c) { return indexed(c, zp_pointer(c, fetch(c)), c->y, 1); }

/* -------------------------------------------------------------------- ALU */
static inline void set_flag(M6502 *c, uint8_t flag, int on) {
    c->p = (uint8_t)(on ? (c->p | flag) : (c->p & ~flag));
}
static inline uint8_t nz(M6502 *c, uint8_t v) {
    c->p = (uint8_t)((c->p & ~(M6502_N | M6502_Z)) | (v & M6502_N) | (v ? 0 : M6502_Z));
    return v;
}

static inline void ora(M6502 *c, uint8_t v) { c->a = nz(c, (uint8_t)(c->a | v)); }
static inline void and_(M6502 *c, uint8_t v) { c->a = nz(c, (uint8_t)(c->a & v)); }
static inline void eor(M6502 *c, uint8_t v) { c->a = nz(c, (uint8_t)(c->a ^ v)); }
static inline void adc(M6502 *c, uint8_t v) {
    unsigned sum = (unsigned)c->a + v + (c->p & M6502_C);
    set_flag(c, M6502_V, (~(c->a ^ v) & (c->a ^ sum) & 0x80) != 0);
    set_flag(c, M6502_C, sum > 0xFF);
    c->a = nz(c, (uint8_t)sum);
}
static inline void sbc(M6502 *c, uint8_t v) { adc(c, (uint8_t)(v ^ 0xFF)); }
static inline void compare(M6502 *c, uint8_t reg, uint8_t v) {
    set_flag(c, M6502_C, reg >= v);
    nz(c, (uint8_t)(reg - v));
}
static inline void cmp(M6502 *c, uint8_t v) { compare(c, c->a, v); }
static inline void cpx(M6502 *c, uint8_t v) { compare(c, c->x, v); }
static inline void cpy(M6502 *c, uint8_t v) { compare(c, c->y, v); }
static inline void lda(M6502 *c, uint8_t v) { c->a = nz(c, v); }
static inline void ldx(M6502 *c, uint8_t v) { c->x = nz(c, v); }
static inline void ldy(M6502 *c, uint8_t v) { c->y = nz(c, v); }
static inline void bit(M6502 *c, uint8_t v) {
    c->p = (uint8_t)((c->p & ~(M6502_N | M6502_V | M6502_Z)) | (v & (M6502_N | M6502_V)) |
                     ((c->a & v) ? 0 : M6502_Z));
}
static inline void nop(M6502 *c, uint8_t v) { (void)c; (void)v; }

/* read-modify-write operations */
static inline uint8_t asl(M6502 *c, uint8_t v) {
    set_flag(c, M6502_C, v & 0x80);
    return nz(c, (uint8_t)(v << 1));
}
static inline uint8_t lsr(M6502 *c, uint8_t v) {
    set_flag(c, M6502_C, v & 0x01);
    return nz(c, (uint8_t)(v >> 1));
}
static inline uint8_t rol(M6502 *c, uint8_t v) {
    uint8_t r = (uint8_t)((v << 1) | (c->p & M6502_C));
    set_flag(c, M6502_C, v & 0x80);
    return nz(c, r);
}
static inline uint8_t ror(M6502 *c, uint8_t v) {
    uint8_t r = (uint8_t)((v >> 1) | ((c->p & M6502_C) << 7));
    set_flag(c, M6502_C, v & 0x01);
    return nz(c, r);
}
static inline uint8_t inc(M6502 *c, uint8_t v) { return nz(c, (uint8_t)(v + 1)); }
static inline uint8_t dec(M6502 *c, uint8_t v) { return nz(c, (uint8_t)(v - 1)); }

/* stable unofficial opcodes */
static inline uint8_t slo(M6502 *c, uint8_t v) { v = asl(c, v); ora(c, v); return v; }
static inline uint8_t rla(M6502 *c, uint8_t v) { v = rol(c, v); and_(c, v); return v; }
static inline uint8_t sre(M6502 *c, uint8_t v) { v = lsr(c, v); eor(c, v); return v; }
static inline uint8_t rra(M6502 *c, uint8_t v) { v = ror(c, v); adc(c, v); return v; }
static inline uint8_t dcp(M6502 *c, uint8_t v) { v = (uint8_t)(v - 1); cmp(c, v); return v; }
static inline uint8_t isc(M6502 *c, uint8_t v) { v = (uint8_t)(v + 1); sbc(c, v); return v; }
static inline void lax(M6502 *c, uint8_t v) { c->a = c->x = nz(c, v); }
static inline void anc(M6502 *c, uint8_t v) {
    and_(c, v);
    set_flag(c, M6502_C, c->a & 0x80);
}
static inline void alr(M6502 *c, uint8_t v) { c->a = lsr(c, (uint8_t)(c->a & v)); }
static inline void arr(M6502 *c, uint8_t v) {
    c->a = nz(c, (uint8_t)(((c->a & v) >> 1) | ((c->p & M6502_C) << 7)));
    set_flag(c, M6502_C, c->a & 0x40);
    set_flag(c, M6502_V, ((c->a >> 6) ^ (c->a >> 5)) & 1);
}
static inline void axs(M6502 *c, uint8_t v) {
    uint8_t t = (uint8_t)(c->a & c->x);
    set_flag(c, M6502_C, t >= v);
    c->x = nz(c, (uint8_t)(t - v));
}

/* unstable opcodes */
static inline void ane(M6502 *c, uint8_t v) { c->a = nz(c, (uint8_t)((c->a | ANE_MAGIC) & c->x & v)); }
static inline void lxa(M6502 *c, uint8_t v) { lax(c, (uint8_t)((c->a | LXA_MAGIC) & v)); }
static inline void las(M6502 *c, uint8_t v) {
    c->s = (uint8_t)(c->s & v);
    c->a = c->x = nz(c, c->s);
}
/* SHA/SHX/SHY/TAS store reg & (base high byte + 1). On a page crossing the
 * stored value also replaces the high byte of the target address. */
static inline void store_high(M6502 *c, uint16_t base, uint8_t index, uint8_t reg) {
    uint16_t ea = indexed(c, base, index, 1);
    uint8_t v = (uint8_t)(reg & ((base >> 8) + 1));
    if ((ea ^ base) & 0xFF00) ea = (uint16_t)((ea & 0x00FF) | (v << 8));
    wr_last(c, ea, v);
}

/* ------------------------------------------------- control flow, interrupts */
static inline void branch(M6502 *c, int taken) {
    uint8_t off = rd_last(c, c->pc);
    c->pc++;
    if (!taken) return;
    rd(c, c->pc);                       /* no poll here: the branch quirk */
    uint16_t target = (uint16_t)(c->pc + (int8_t)off);
    if ((target ^ c->pc) & 0xFF00)
        rd_last(c, (uint16_t)((c->pc & 0xFF00) | (target & 0x00FF)));
    c->pc = target;
}

/* Cycles 3-7 of BRK, IRQ and NMI. The vector is chosen after the fourth cycle,
 * so an NMI detected by then takes over. There is no poll here, so at least one
 * handler instruction runs before the next interrupt. */
static void interrupt(M6502 *c, uint8_t b_flag) {
    push(c, (uint8_t)(c->pc >> 8));
    push(c, (uint8_t)c->pc);
    int nmi = c->poll_nmi;
    if (nmi) c->nmi_pending = 0;
    uint16_t vec = nmi ? VEC_NMI : VEC_IRQ;
    push(c, (uint8_t)(c->p | M6502_U | b_flag));
    c->p |= M6502_I;
    uint8_t lo = rd(c, vec);
    uint8_t hi = rd(c, (uint16_t)(vec + 1));
    c->pc = (uint16_t)(lo | (hi << 8));
}

/* ----------------------------------------------------------------- decode */
/* read instruction: fn(c, value) */
#define R(code, mode, fn) case code: fn(c, rd_last(c, mode(c))); break;
/* store: value expression */
#define W(code, mode, value) case code: { uint16_t ea_ = mode(c); wr_last(c, ea_, (uint8_t)(value)); } break;
/* read-modify-write: the old value is written back first */
#define M(code, mode, fn) case code: { uint16_t ea_ = mode(c); uint8_t v_ = rd(c, ea_); \
    wr(c, ea_, v_); wr_last(c, ea_, fn(c, v_)); } break;
/* two-cycle implied instruction */
#define I(code, stmt) case code: rd_last(c, c->pc); stmt; break;

static void execute(M6502 *c, uint8_t op) {
    switch (op) {
    /* loads */
    R(0xA9, a_imm, lda) R(0xA5, a_zp, lda) R(0xB5, a_zpx, lda) R(0xAD, a_abs, lda)
    R(0xBD, a_abx_r, lda) R(0xB9, a_aby_r, lda) R(0xA1, a_izx, lda) R(0xB1, a_izy_r, lda)
    R(0xA2, a_imm, ldx) R(0xA6, a_zp, ldx) R(0xB6, a_zpy, ldx) R(0xAE, a_abs, ldx) R(0xBE, a_aby_r, ldx)
    R(0xA0, a_imm, ldy) R(0xA4, a_zp, ldy) R(0xB4, a_zpx, ldy) R(0xAC, a_abs, ldy) R(0xBC, a_abx_r, ldy)

    /* stores */
    W(0x85, a_zp, c->a) W(0x95, a_zpx, c->a) W(0x8D, a_abs, c->a) W(0x9D, a_abx_w, c->a)
    W(0x99, a_aby_w, c->a) W(0x81, a_izx, c->a) W(0x91, a_izy_w, c->a)
    W(0x86, a_zp, c->x) W(0x96, a_zpy, c->x) W(0x8E, a_abs, c->x)
    W(0x84, a_zp, c->y) W(0x94, a_zpx, c->y) W(0x8C, a_abs, c->y)

    /* ALU */
    R(0x09, a_imm, ora) R(0x05, a_zp, ora) R(0x15, a_zpx, ora) R(0x0D, a_abs, ora)
    R(0x1D, a_abx_r, ora) R(0x19, a_aby_r, ora) R(0x01, a_izx, ora) R(0x11, a_izy_r, ora)
    R(0x29, a_imm, and_) R(0x25, a_zp, and_) R(0x35, a_zpx, and_) R(0x2D, a_abs, and_)
    R(0x3D, a_abx_r, and_) R(0x39, a_aby_r, and_) R(0x21, a_izx, and_) R(0x31, a_izy_r, and_)
    R(0x49, a_imm, eor) R(0x45, a_zp, eor) R(0x55, a_zpx, eor) R(0x4D, a_abs, eor)
    R(0x5D, a_abx_r, eor) R(0x59, a_aby_r, eor) R(0x41, a_izx, eor) R(0x51, a_izy_r, eor)
    R(0x69, a_imm, adc) R(0x65, a_zp, adc) R(0x75, a_zpx, adc) R(0x6D, a_abs, adc)
    R(0x7D, a_abx_r, adc) R(0x79, a_aby_r, adc) R(0x61, a_izx, adc) R(0x71, a_izy_r, adc)
    R(0xE9, a_imm, sbc) R(0xE5, a_zp, sbc) R(0xF5, a_zpx, sbc) R(0xED, a_abs, sbc)
    R(0xFD, a_abx_r, sbc) R(0xF9, a_aby_r, sbc) R(0xE1, a_izx, sbc) R(0xF1, a_izy_r, sbc)
    R(0xC9, a_imm, cmp) R(0xC5, a_zp, cmp) R(0xD5, a_zpx, cmp) R(0xCD, a_abs, cmp)
    R(0xDD, a_abx_r, cmp) R(0xD9, a_aby_r, cmp) R(0xC1, a_izx, cmp) R(0xD1, a_izy_r, cmp)
    R(0xE0, a_imm, cpx) R(0xE4, a_zp, cpx) R(0xEC, a_abs, cpx)
    R(0xC0, a_imm, cpy) R(0xC4, a_zp, cpy) R(0xCC, a_abs, cpy)
    R(0x24, a_zp, bit) R(0x2C, a_abs, bit)

    /* shifts, INC, DEC */
    I(0x0A, c->a = asl(c, c->a))
    M(0x06, a_zp, asl) M(0x16, a_zpx, asl) M(0x0E, a_abs, asl) M(0x1E, a_abx_w, asl)
    I(0x4A, c->a = lsr(c, c->a))
    M(0x46, a_zp, lsr) M(0x56, a_zpx, lsr) M(0x4E, a_abs, lsr) M(0x5E, a_abx_w, lsr)
    I(0x2A, c->a = rol(c, c->a))
    M(0x26, a_zp, rol) M(0x36, a_zpx, rol) M(0x2E, a_abs, rol) M(0x3E, a_abx_w, rol)
    I(0x6A, c->a = ror(c, c->a))
    M(0x66, a_zp, ror) M(0x76, a_zpx, ror) M(0x6E, a_abs, ror) M(0x7E, a_abx_w, ror)
    M(0xE6, a_zp, inc) M(0xF6, a_zpx, inc) M(0xEE, a_abs, inc) M(0xFE, a_abx_w, inc)
    M(0xC6, a_zp, dec) M(0xD6, a_zpx, dec) M(0xCE, a_abs, dec) M(0xDE, a_abx_w, dec)

    /* registers and flags */
    I(0xAA, c->x = nz(c, c->a))
    I(0x8A, c->a = nz(c, c->x))
    I(0xA8, c->y = nz(c, c->a))
    I(0x98, c->a = nz(c, c->y))
    I(0xBA, c->x = nz(c, c->s))
    I(0x9A, c->s = c->x)
    I(0xE8, c->x = inc(c, c->x))
    I(0xCA, c->x = dec(c, c->x))
    I(0xC8, c->y = inc(c, c->y))
    I(0x88, c->y = dec(c, c->y))
    I(0x18, set_flag(c, M6502_C, 0))
    I(0x38, set_flag(c, M6502_C, 1))
    I(0x58, set_flag(c, M6502_I, 0))
    I(0x78, set_flag(c, M6502_I, 1))
    I(0xB8, set_flag(c, M6502_V, 0))
    I(0xD8, set_flag(c, M6502_D, 0))
    I(0xF8, set_flag(c, M6502_D, 1))

    /* branches */
    case 0x10: branch(c, !(c->p & M6502_N)); break;
    case 0x30: branch(c, c->p & M6502_N); break;
    case 0x50: branch(c, !(c->p & M6502_V)); break;
    case 0x70: branch(c, c->p & M6502_V); break;
    case 0x90: branch(c, !(c->p & M6502_C)); break;
    case 0xB0: branch(c, c->p & M6502_C); break;
    case 0xD0: branch(c, !(c->p & M6502_Z)); break;
    case 0xF0: branch(c, c->p & M6502_Z); break;

    /* jumps, calls, stack */
    case 0x4C: { /* JMP abs */
        uint8_t lo = fetch(c);
        uint8_t hi = rd_last(c, c->pc);
        c->pc = (uint16_t)(lo | (hi << 8));
        break;
    }
    case 0x6C: { /* JMP (abs): the pointer does not cross a page */
        uint16_t ptr = a_abs(c);
        uint8_t lo = rd(c, ptr);
        uint8_t hi = rd_last(c, (uint16_t)((ptr & 0xFF00) | ((ptr + 1) & 0x00FF)));
        c->pc = (uint16_t)(lo | (hi << 8));
        break;
    }
    case 0x20: { /* JSR */
        uint8_t lo = fetch(c);
        rd(c, stack_addr(c));
        push(c, (uint8_t)(c->pc >> 8));
        push(c, (uint8_t)c->pc);
        uint8_t hi = rd_last(c, c->pc);
        c->pc = (uint16_t)(lo | (hi << 8));
        break;
    }
    case 0x60: { /* RTS */
        rd(c, c->pc);
        rd(c, stack_addr(c));
        uint8_t lo = pull(c);
        uint8_t hi = pull(c);
        c->pc = (uint16_t)(lo | (hi << 8));
        rd_last(c, c->pc);
        c->pc++;
        break;
    }
    case 0x40: { /* RTI: the restored I flag applies at once */
        rd(c, c->pc);
        rd(c, stack_addr(c));
        set_p(c, pull(c));
        uint8_t lo = pull(c);
        c->s++;
        uint8_t hi = rd_last(c, stack_addr(c));
        c->pc = (uint16_t)(lo | (hi << 8));
        break;
    }
    case 0x00: /* BRK */
        fetch(c);                       /* padding byte */
        interrupt(c, M6502_B);
        break;
    case 0x48: /* PHA */
        rd(c, c->pc);
        poll(c);
        push(c, c->a);
        break;
    case 0x08: /* PHP */
        rd(c, c->pc);
        poll(c);
        push(c, (uint8_t)(c->p | M6502_B | M6502_U));
        break;
    case 0x68: /* PLA */
        rd(c, c->pc);
        rd(c, stack_addr(c));
        c->s++;
        c->a = nz(c, rd_last(c, stack_addr(c)));
        break;
    case 0x28: /* PLP */
        rd(c, c->pc);
        rd(c, stack_addr(c));
        c->s++;
        set_p(c, rd_last(c, stack_addr(c)));
        break;

    /* NOPs, official and not */
    I(0xEA, (void)0)
    I(0x1A, (void)0) I(0x3A, (void)0) I(0x5A, (void)0)
    I(0x7A, (void)0) I(0xDA, (void)0) I(0xFA, (void)0)
    R(0x80, a_imm, nop) R(0x82, a_imm, nop) R(0x89, a_imm, nop) R(0xC2, a_imm, nop) R(0xE2, a_imm, nop)
    R(0x04, a_zp, nop) R(0x44, a_zp, nop) R(0x64, a_zp, nop)
    R(0x14, a_zpx, nop) R(0x34, a_zpx, nop) R(0x54, a_zpx, nop)
    R(0x74, a_zpx, nop) R(0xD4, a_zpx, nop) R(0xF4, a_zpx, nop)
    R(0x0C, a_abs, nop)
    R(0x1C, a_abx_r, nop) R(0x3C, a_abx_r, nop) R(0x5C, a_abx_r, nop)
    R(0x7C, a_abx_r, nop) R(0xDC, a_abx_r, nop) R(0xFC, a_abx_r, nop)

    /* unofficial read-modify-write */
#define UNOFFICIAL_RMW(base, fn) \
    M(base + 0x03, a_izx, fn) M(base + 0x07, a_zp, fn) M(base + 0x0F, a_abs, fn) \
    M(base + 0x13, a_izy_w, fn) M(base + 0x17, a_zpx, fn) M(base + 0x1B, a_aby_w, fn) \
    M(base + 0x1F, a_abx_w, fn)
    UNOFFICIAL_RMW(0x00, slo)
    UNOFFICIAL_RMW(0x20, rla)
    UNOFFICIAL_RMW(0x40, sre)
    UNOFFICIAL_RMW(0x60, rra)
    UNOFFICIAL_RMW(0xC0, dcp)
    UNOFFICIAL_RMW(0xE0, isc)
#undef UNOFFICIAL_RMW

    /* other unofficial */
    W(0x83, a_izx, c->a & c->x) W(0x87, a_zp, c->a & c->x)
    W(0x8F, a_abs, c->a & c->x) W(0x97, a_zpy, c->a & c->x)
    R(0xA3, a_izx, lax) R(0xA7, a_zp, lax) R(0xAF, a_abs, lax)
    R(0xB3, a_izy_r, lax) R(0xB7, a_zpy, lax) R(0xBF, a_aby_r, lax)
    R(0x0B, a_imm, anc) R(0x2B, a_imm, anc)
    R(0x4B, a_imm, alr) R(0x6B, a_imm, arr) R(0xCB, a_imm, axs) R(0xEB, a_imm, sbc)

    /* unstable */
    R(0x8B, a_imm, ane) R(0xAB, a_imm, lxa) R(0xBB, a_aby_r, las)
    case 0x93: { /* SHA (zp),Y */
        uint16_t base = zp_pointer(c, fetch(c));
        store_high(c, base, c->y, (uint8_t)(c->a & c->x));
        break;
    }
    case 0x9F: store_high(c, a_abs(c), c->y, (uint8_t)(c->a & c->x)); break; /* SHA */
    case 0x9E: store_high(c, a_abs(c), c->y, c->x); break;                   /* SHX */
    case 0x9C: store_high(c, a_abs(c), c->x, c->y); break;                   /* SHY */
    case 0x9B: { /* TAS */
        uint16_t base = a_abs(c);
        c->s = (uint8_t)(c->a & c->x);
        store_high(c, base, c->y, c->s);
        break;
    }

    /* KIL: the CPU locks up until reset */
    case 0x02: case 0x12: case 0x22: case 0x32: case 0x42: case 0x52:
    case 0x62: case 0x72: case 0x92: case 0xB2: case 0xD2: case 0xF2:
        rd(c, c->pc);
        c->jammed = 1;
        break;
    }
}

#undef R
#undef W
#undef M
#undef I

/* ------------------------------------------------------------- public API */
void m6502_init(M6502 *c) {
    M6502Bus bus = c->bus;
    memset(c, 0, sizeof *c);
    c->bus = bus;
    c->p = M6502_I | M6502_U;
}

void m6502_reset(M6502 *c) {
    c->jammed = 0;
    rd(c, c->pc);
    rd(c, c->pc);
    for (int i = 0; i < 3; i++) { rd(c, stack_addr(c)); c->s--; }  /* pushes turned into reads */
    c->p |= M6502_I;
    uint8_t lo = rd(c, VEC_RESET);
    uint8_t hi = rd(c, VEC_RESET + 1);
    c->pc = (uint16_t)(lo | (hi << 8));
    c->nmi_pending = 0;
    c->poll_nmi = c->poll_irq = 0;
    c->take_int = 0;
}

int m6502_step(M6502 *c) {
    uint64_t start = c->cycles;
    if (c->jammed) {
        rd(c, 0xFFFF);
    } else if (c->take_int) {
        c->take_int = 0;
        rd(c, c->pc);                   /* the opcode fetch is suppressed */
        rd(c, c->pc);
        interrupt(c, 0);
    } else {
        execute(c, fetch(c));
    }
    return (int)(c->cycles - start);
}
