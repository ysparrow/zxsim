/*
 * z80.c - cycle-exact Z80 interpreter (see include/z80.h for the contract).
 *
 * Decoding is done on the classic x/y/z/p/q fields of the opcode. Every bus
 * cycle goes through the small helpers below (m1/rd/wr/cyc/io_in/io_out) which
 * implement the Fuse contention/timing convention.
 */
#include "z80.h"

#include <stddef.h>
#include <string.h>

#if !defined(_MSC_VER) && (!defined(__BYTE_ORDER__) || __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__)
#error "z80.c needs a little-endian host"
#endif

/* ------------------------------------------------------------------ flags */
enum { FC = 0x01, FN = 0x02, FP = 0x04, FX = 0x08, FH = 0x10, FY = 0x20, FZ = 0x40, FS = 0x80 };

/* even_par[v] == 1 when v has an even number of set bits. */
#define P2(n) n, n ^ 1, n ^ 1, n
#define P4(n) P2(n), P2(n ^ 1), P2(n ^ 1), P2(n)
#define P6(n) P4(n), P4(n ^ 1), P4(n ^ 1), P4(n)
static const uint8_t even_par[256] = { P6(1), P6(0), P6(0), P6(1) };

static inline uint8_t sz53(uint8_t v) { return (uint8_t)((v & (FS | FX | FY)) | (v ? 0 : FZ)); }
static inline uint8_t sz53p(uint8_t v) { return (uint8_t)(sz53(v) | (even_par[v] << 2)); }

/* ----------------------------------------------------- register accessors */
/* Byte offsets of the 8-bit registers inside the struct (little endian). */
#define OFF_A (offsetof(Z80, af) + 1)
#define OFF_F (offsetof(Z80, af))
#define OFF_B (offsetof(Z80, bc) + 1)
#define OFF_C (offsetof(Z80, bc))
#define OFF_D (offsetof(Z80, de) + 1)
#define OFF_E (offsetof(Z80, de))
#define OFF_H (offsetof(Z80, hl) + 1)
#define OFF_L (offsetof(Z80, hl))

#define R8(c, off) (*((uint8_t *)(c) + (off)))
#define RA R8(c, OFF_A)
#define RF R8(c, OFF_F)
#define RB R8(c, OFF_B)
#define RC R8(c, OFF_C)
#define RH R8(c, OFF_H)
#define RL R8(c, OFF_L)

/* idx 0..7 = B C D E H L (HL) A ; mode 0 = HL, 1 = IX, 2 = IY (H/L only). */
static inline uint8_t *r8p(Z80 *c, unsigned idx, int mode) {
    static const uint8_t base[8] = { OFF_B, OFF_C, OFF_D, OFF_E, OFF_H, OFF_L, 0, OFF_A };
    size_t off = base[idx];
    if (mode && (idx == 4 || idx == 5)) {
        size_t ixoff = mode == 1 ? offsetof(Z80, ix) : offsetof(Z80, iy);
        off = ixoff + (idx == 4 ? 1 : 0);
    }
    return (uint8_t *)c + off;
}

/* p: 0 BC, 1 DE, 2 HL/IX/IY, 3 SP */
static inline uint16_t *r16p(Z80 *c, unsigned p, int mode) {
    switch (p) {
    case 0: return &c->bc;
    case 1: return &c->de;
    case 2: return mode == 0 ? &c->hl : (mode == 1 ? &c->ix : &c->iy);
    default: return &c->sp;
    }
}

#define SETF(v) do { uint8_t f_ = (uint8_t)(v); RF = f_; c->q = f_; } while (0)

/* ----------------------------------------------------------- bus cycles */
static inline void delay(Z80 *c, uint16_t a) {
    if (c->bus.mem_delay) c->tstates += c->bus.mem_delay(c->bus.ctx, a, c->tstates);
}
/* contended internal cycle(s): n T-states on address a */
static inline void cyc(Z80 *c, uint16_t a, uint32_t n) {
    delay(c, a);
    c->tstates += n;
}
/* k consecutive 1-T internal cycles on address a (each contended separately) */
static inline void cyc1n(Z80 *c, uint16_t a, int k) {
    while (k--) { delay(c, a); c->tstates += 1; }
}
static inline uint16_t ir(const Z80 *c) { return (uint16_t)((c->i << 8) | c->r); }

static inline uint8_t rd(Z80 *c, uint16_t a) {
    delay(c, a);
    c->tstates += 3;
    return c->bus.read(c->bus.ctx, a);
}
static inline void wr(Z80 *c, uint16_t a, uint8_t v) {
    delay(c, a);
    c->tstates += 3;
    c->bus.write(c->bus.ctx, a, v);
}
static inline void inc_r(Z80 *c) { c->r = (uint8_t)((c->r & 0x80) | ((c->r + 1) & 0x7F)); }

/* M1 cycle at pc (4 T), R++, PC is NOT touched. */
static inline uint8_t m1_at(Z80 *c, uint16_t pc) {
    delay(c, pc);
    c->tstates += 4;
    inc_r(c);
    return c->bus.fetch ? c->bus.fetch(c->bus.ctx, pc) : c->bus.read(c->bus.ctx, pc);
}
static inline uint8_t m1(Z80 *c) {
    uint16_t pc = c->pc;
    uint8_t op = m1_at(c, pc);
    c->pc = (uint16_t)(pc + 1);
    return op;
}

/* port contention helpers (Fuse "preio"/"postio") */
static inline int port_hi_contended(uint16_t port) { return (port & 0xC000) == 0x4000; }
static inline void io_pre(Z80 *c, uint16_t port) {
    if (port_hi_contended(port)) delay(c, port);
    c->tstates += 1;
}
static inline void io_post(Z80 *c, uint16_t port) {
    if (port & 1) {
        if (port_hi_contended(port)) {
            cyc1n(c, port, 3);
        } else {
            c->tstates += 3;
        }
    } else {
        delay(c, port_hi_contended(port) ? port : (uint16_t)(0x4000 | (port & 0x3FFF)));
        c->tstates += 3;
    }
}
static inline uint8_t io_in(Z80 *c, uint16_t port) {
    io_pre(c, port);
    uint8_t v = c->bus.in(c->bus.ctx, port);
    io_post(c, port);
    return v;
}
static inline void io_out(Z80 *c, uint16_t port, uint8_t v) {
    io_pre(c, port);
    c->bus.out(c->bus.ctx, port, v);
    io_post(c, port);
}

static inline void push16(Z80 *c, uint16_t v) {
    wr(c, --c->sp, (uint8_t)(v >> 8));
    wr(c, --c->sp, (uint8_t)v);
}
static inline uint16_t pop16(Z80 *c) {
    uint8_t lo = rd(c, c->sp++);
    uint8_t hi = rd(c, c->sp++);
    return (uint16_t)(lo | (hi << 8));
}

/* ------------------------------------------------------------------- ALU */
static inline void add8(Z80 *c, uint8_t v, unsigned carry) {
    unsigned a = RA, res = a + v + carry;
    uint8_t f = sz53((uint8_t)res);
    if (res > 0xFF) f |= FC;
    f |= (uint8_t)((a ^ v ^ res) & FH);
    f |= (uint8_t)(((a ^ ~v) & (a ^ res) & 0x80) ? FP : 0);
    RA = (uint8_t)res;
    SETF(f);
}
static inline uint8_t sub8_f(Z80 *c, uint8_t v, unsigned carry, uint8_t *res_out) {
    unsigned a = RA, res = a - v - carry;
    uint8_t f = (uint8_t)(FN | (res & 0x100 ? FC : 0));
    f |= (uint8_t)((a ^ v ^ res) & FH);
    f |= (uint8_t)(((a ^ v) & (a ^ res) & 0x80) ? FP : 0);
    *res_out = (uint8_t)res;
    return f;
}
static inline void sub8(Z80 *c, uint8_t v, unsigned carry) {
    uint8_t res;
    uint8_t f = sub8_f(c, v, carry, &res);
    RA = res;
    SETF(f | sz53(res));
}
static inline void cp8(Z80 *c, uint8_t v) {
    uint8_t res;
    uint8_t f = sub8_f(c, v, 0, &res);
    SETF(f | (res & FS) | (res ? 0 : FZ) | (v & (FX | FY)));
}
static void alu(Z80 *c, unsigned y, uint8_t v) {
    switch (y) {
    case 0: add8(c, v, 0); break;
    case 1: add8(c, v, RF & FC); break;
    case 2: sub8(c, v, 0); break;
    case 3: sub8(c, v, RF & FC); break;
    case 4: RA &= v; SETF(sz53p(RA) | FH); break;
    case 5: RA ^= v; SETF(sz53p(RA)); break;
    case 6: RA |= v; SETF(sz53p(RA)); break;
    default: cp8(c, v); break;
    }
}
static inline uint8_t inc8(Z80 *c, uint8_t v) {
    uint8_t r = (uint8_t)(v + 1);
    SETF((RF & FC) | sz53(r) | ((r & 0x0F) == 0 ? FH : 0) | (r == 0x80 ? FP : 0));
    return r;
}
static inline uint8_t dec8(Z80 *c, uint8_t v) {
    uint8_t r = (uint8_t)(v - 1);
    SETF((RF & FC) | FN | sz53(r) | ((v & 0x0F) == 0 ? FH : 0) | (r == 0x7F ? FP : 0));
    return r;
}
/* ADD rr,rr: dst is the destination register (HL/IX/IY) */
static inline void add16(Z80 *c, uint16_t *dst, uint16_t v) {
    uint32_t a = *dst, res = a + v;
    c->wz = (uint16_t)(a + 1);
    *dst = (uint16_t)res;
    SETF((RF & (FS | FZ | FP)) | ((res >> 8) & (FX | FY)) | (((a ^ v ^ res) >> 8) & FH) |
         (res > 0xFFFF ? FC : 0));
}
static inline void adc16(Z80 *c, uint16_t v) {
    uint32_t a = c->hl, res = a + v + (RF & FC);
    c->wz = (uint16_t)(a + 1);
    c->hl = (uint16_t)res;
    SETF(((res >> 8) & (FS | FX | FY)) | ((res & 0xFFFF) ? 0 : FZ) | (((a ^ v ^ res) >> 8) & FH) |
         ((((a ^ ~(uint32_t)v) & (a ^ res)) & 0x8000) ? FP : 0) | (res > 0xFFFF ? FC : 0));
}
static inline void sbc16(Z80 *c, uint16_t v) {
    uint32_t a = c->hl, res = a - v - (RF & FC);
    c->wz = (uint16_t)(a + 1);
    c->hl = (uint16_t)res;
    SETF(FN | ((res >> 8) & (FS | FX | FY)) | ((res & 0xFFFF) ? 0 : FZ) | (((a ^ v ^ res) >> 8) & FH) |
         ((((a ^ v) & (a ^ res)) & 0x8000) ? FP : 0) | ((res & 0x10000) ? FC : 0));
}

static uint8_t rot(Z80 *c, unsigned y, uint8_t v) {
    uint8_t r, cy;
    switch (y) {
    case 0: cy = v >> 7; r = (uint8_t)((v << 1) | cy); break;                 /* RLC */
    case 1: cy = v & 1; r = (uint8_t)((v >> 1) | (cy << 7)); break;           /* RRC */
    case 2: cy = v >> 7; r = (uint8_t)((v << 1) | (RF & FC)); break;          /* RL  */
    case 3: cy = v & 1; r = (uint8_t)((v >> 1) | ((RF & FC) << 7)); break;    /* RR  */
    case 4: cy = v >> 7; r = (uint8_t)(v << 1); break;                        /* SLA */
    case 5: cy = v & 1; r = (uint8_t)((v & 0x80) | (v >> 1)); break;          /* SRA */
    case 6: cy = v >> 7; r = (uint8_t)((v << 1) | 1); break;                  /* SLL */
    default: cy = v & 1; r = (uint8_t)(v >> 1); break;                        /* SRL */
    }
    SETF(sz53p(r) | cy);
    return r;
}

static inline void bit_op(Z80 *c, unsigned n, uint8_t v, uint8_t xy) {
    uint8_t f = (uint8_t)((RF & FC) | FH | (xy & (FX | FY)));
    if (!(v & (1u << n))) f |= FZ | FP;
    if (n == 7 && (v & 0x80)) f |= FS;
    SETF(f);
}

static inline int cond(const Z80 *c, unsigned y) {
    static const uint8_t mask[4] = { FZ, FC, FP, FS };
    uint8_t m = mask[y >> 1];
    return (y & 1) ? ((c->af & m) != 0) : ((c->af & m) == 0);
}

static void daa(Z80 *c) {
    uint8_t a = RA, add = 0, carry = RF & FC;
    if ((RF & FH) || (a & 0x0F) > 9) add = 6;
    if (carry || a > 0x99) add |= 0x60;
    if (a > 0x99) carry = FC;
    if (RF & FN) sub8(c, add, 0); else add8(c, add, 0);
    SETF((RF & ~(FC | FP)) | carry | (even_par[RA] << 2));
}

/* effective address for (HL)/(IX+d)/(IY+d). For the indexed forms this reads
 * the displacement and burns the 5 extra T-states on PC. */
static inline uint16_t ea(Z80 *c, int mode) {
    if (!mode) return c->hl;
    uint16_t pc = c->pc;
    int8_t d = (int8_t)rd(c, pc);
    cyc1n(c, pc, 5);
    c->pc = (uint16_t)(pc + 1);
    c->wz = (uint16_t)((mode == 1 ? c->ix : c->iy) + d);
    return c->wz;
}

static inline void jr(Z80 *c) {
    uint16_t pc = c->pc;
    int8_t d = (int8_t)rd(c, pc);
    cyc1n(c, pc, 5);
    c->pc = (uint16_t)(pc + d + 1);
    c->wz = c->pc;
}

/* -------------------------------------------------------- main opcode map */
static void exec_main(Z80 *c, uint8_t op, int mode, uint8_t last_q) {
    unsigned x = op >> 6, y = (op >> 3) & 7, z = op & 7, p = y >> 1, q = y & 1;

    switch (x) {
    case 0:
        switch (z) {
        case 0:
            switch (y) {
            case 0: break;
            case 1: { uint16_t t = c->af; c->af = c->af_; c->af_ = t; break; }
            case 2: /* DJNZ */
                cyc(c, ir(c), 1);
                if (--RB) { jr(c); }
                else { cyc(c, c->pc, 3); c->pc++; }
                break;
            case 3: jr(c); break;
            default:
                if (cond(c, y - 4)) { jr(c); }
                else { cyc(c, c->pc, 3); c->pc++; }
                break;
            }
            break;
        case 1:
            if (!q) { /* LD rr,nn */
                uint8_t lo = rd(c, c->pc++);
                uint8_t hi = rd(c, c->pc++);
                *r16p(c, p, mode) = (uint16_t)(lo | (hi << 8));
            } else { /* ADD HL,rr */
                cyc1n(c, ir(c), 7);
                uint16_t v = *r16p(c, p, mode);
                add16(c, r16p(c, 2, mode), v);
            }
            break;
        case 2:
            switch (y) {
            case 0: c->wz = (uint16_t)(((c->bc + 1) & 0xFF) | (RA << 8)); wr(c, c->bc, RA); break;
            case 1: c->wz = (uint16_t)(c->bc + 1); RA = rd(c, c->bc); break;
            case 2: c->wz = (uint16_t)(((c->de + 1) & 0xFF) | (RA << 8)); wr(c, c->de, RA); break;
            case 3: c->wz = (uint16_t)(c->de + 1); RA = rd(c, c->de); break;
            case 4: case 5: { /* LD (nn),HL / LD HL,(nn) */
                uint16_t nn = rd(c, c->pc++);
                nn |= (uint16_t)(rd(c, c->pc++) << 8);
                uint16_t *hl = r16p(c, 2, mode);
                if (y == 4) {
                    wr(c, nn, (uint8_t)*hl);
                    c->wz = (uint16_t)(nn + 1);
                    wr(c, c->wz, (uint8_t)(*hl >> 8));
                } else {
                    uint8_t lo = rd(c, nn);
                    c->wz = (uint16_t)(nn + 1);
                    uint8_t hi = rd(c, c->wz);
                    *hl = (uint16_t)(lo | (hi << 8));
                }
                break;
            }
            case 6: { /* LD (nn),A */
                uint16_t nn = rd(c, c->pc++);
                nn |= (uint16_t)(rd(c, c->pc++) << 8);
                c->wz = (uint16_t)(((nn + 1) & 0xFF) | (RA << 8));
                wr(c, nn, RA);
                break;
            }
            default: { /* LD A,(nn) */
                uint16_t nn = rd(c, c->pc++);
                nn |= (uint16_t)(rd(c, c->pc++) << 8);
                c->wz = (uint16_t)(nn + 1);
                RA = rd(c, nn);
                break;
            }
            }
            break;
        case 3: /* INC/DEC rr */
            cyc1n(c, ir(c), 2);
            if (!q) (*r16p(c, p, mode))++; else (*r16p(c, p, mode))--;
            break;
        case 4: case 5: { /* INC/DEC r, (HL), (IX+d) */
            if (y == 6) {
                uint16_t a = ea(c, mode);
                uint8_t v = rd(c, a);
                cyc(c, a, 1);
                v = (z == 4) ? inc8(c, v) : dec8(c, v);
                wr(c, a, v);
            } else {
                uint8_t *r = r8p(c, y, mode);
                *r = (z == 4) ? inc8(c, *r) : dec8(c, *r);
            }
            break;
        }
        case 6: /* LD r,n */
            if (y == 6) {
                if (!mode) {
                    uint8_t n = rd(c, c->pc++);
                    wr(c, c->hl, n);
                } else {
                    uint16_t pc = c->pc;
                    int8_t d = (int8_t)rd(c, pc);
                    uint8_t n = rd(c, (uint16_t)(pc + 1));
                    cyc1n(c, (uint16_t)(pc + 1), 2);
                    c->pc = (uint16_t)(pc + 2);
                    c->wz = (uint16_t)((mode == 1 ? c->ix : c->iy) + d);
                    wr(c, c->wz, n);
                }
            } else {
                *r8p(c, y, mode) = rd(c, c->pc++);
            }
            break;
        default: /* z == 7 */
            switch (y) {
            case 0: { /* RLCA */
                RA = (uint8_t)((RA << 1) | (RA >> 7));
                SETF((RF & (FP | FZ | FS)) | (RA & (FC | FX | FY)));
                break;
            }
            case 1: { /* RRCA */
                uint8_t f = (uint8_t)((RF & (FP | FZ | FS)) | (RA & FC));
                RA = (uint8_t)((RA >> 1) | (RA << 7));
                SETF(f | (RA & (FX | FY)));
                break;
            }
            case 2: { /* RLA */
                uint8_t old = RA;
                RA = (uint8_t)((old << 1) | (RF & FC));
                SETF((RF & (FP | FZ | FS)) | (RA & (FX | FY)) | (old >> 7));
                break;
            }
            case 3: { /* RRA */
                uint8_t old = RA;
                RA = (uint8_t)((old >> 1) | (RF << 7));
                SETF((RF & (FP | FZ | FS)) | (RA & (FX | FY)) | (old & FC));
                break;
            }
            case 4: daa(c); break;
            case 5: /* CPL */
                RA ^= 0xFF;
                SETF((RF & (FC | FP | FZ | FS)) | (RA & (FX | FY)) | FN | FH);
                break;
            case 6: /* SCF */
                SETF((RF & (FP | FZ | FS)) | (((last_q ^ RF) | RA) & (FX | FY)) | FC);
                break;
            default: /* CCF */
                SETF((RF & (FP | FZ | FS)) | ((RF & FC) ? FH : FC) | (((last_q ^ RF) | RA) & (FX | FY)));
                break;
            }
            break;
        }
        break;

    case 1:
        if (op == 0x76) { /* HALT */
            c->halted = 1;
            c->pc--;
        } else if (z == 6) { /* LD r,(HL)/(IX+d) */
            uint16_t a = ea(c, mode);
            *r8p(c, y, 0) = rd(c, a);
        } else if (y == 6) { /* LD (HL)/(IX+d),r */
            uint16_t a = ea(c, mode);
            wr(c, a, *r8p(c, z, 0));
        } else {
            *r8p(c, y, mode) = *r8p(c, z, mode);
        }
        break;

    case 2:
        if (z == 6) {
            uint16_t a = ea(c, mode);
            alu(c, y, rd(c, a));
        } else {
            alu(c, y, *r8p(c, z, mode));
        }
        break;

    default: /* x == 3 */
        switch (z) {
        case 0: /* RET cc */
            cyc(c, ir(c), 1);
            if (cond(c, y)) { c->pc = pop16(c); c->wz = c->pc; }
            break;
        case 1:
            if (!q) { /* POP rr */
                uint16_t v = pop16(c);
                if (p == 3) c->af = v; else *r16p(c, p, mode) = v;
            } else {
                switch (p) {
                case 0: c->pc = pop16(c); c->wz = c->pc; break; /* RET */
                case 1: { /* EXX */
                    uint16_t t;
                    t = c->bc; c->bc = c->bc_; c->bc_ = t;
                    t = c->de; c->de = c->de_; c->de_ = t;
                    t = c->hl; c->hl = c->hl_; c->hl_ = t;
                    break;
                }
                case 2: c->pc = *r16p(c, 2, mode); break; /* JP (HL) */
                default: /* LD SP,HL */
                    cyc1n(c, ir(c), 2);
                    c->sp = *r16p(c, 2, mode);
                    break;
                }
            }
            break;
        case 2: { /* JP cc,nn */
            uint8_t lo = rd(c, c->pc++);
            uint8_t hi = rd(c, c->pc);
            c->wz = (uint16_t)(lo | (hi << 8));
            if (cond(c, y)) c->pc = c->wz; else c->pc++;
            break;
        }
        case 3:
            switch (y) {
            case 0: { /* JP nn */
                uint8_t lo = rd(c, c->pc++);
                uint8_t hi = rd(c, c->pc);
                c->wz = (uint16_t)(lo | (hi << 8));
                c->pc = c->wz;
                break;
            }
            case 2: { /* OUT (n),A */
                uint8_t n = rd(c, c->pc++);
                uint16_t port = (uint16_t)(n | (RA << 8));
                c->wz = (uint16_t)(((n + 1) & 0xFF) | (RA << 8));
                io_out(c, port, RA);
                break;
            }
            case 3: { /* IN A,(n) */
                uint8_t n = rd(c, c->pc++);
                uint16_t port = (uint16_t)(n | (RA << 8));
                RA = io_in(c, port);
                c->wz = (uint16_t)(port + 1);
                break;
            }
            case 4: { /* EX (SP),HL */
                uint16_t *hl = r16p(c, 2, mode);
                uint8_t lo = rd(c, c->sp);
                uint16_t sp1 = (uint16_t)(c->sp + 1);
                uint8_t hi = rd(c, sp1);
                cyc(c, sp1, 1);
                wr(c, sp1, (uint8_t)(*hl >> 8));
                wr(c, c->sp, (uint8_t)*hl);
                cyc1n(c, c->sp, 2);
                *hl = c->wz = (uint16_t)(lo | (hi << 8));
                break;
            }
            case 5: { uint16_t t = c->de; c->de = c->hl; c->hl = t; break; } /* EX DE,HL */
            case 6: c->iff1 = c->iff2 = 0; break; /* DI */
            default: /* EI */
                c->iff1 = c->iff2 = 1;
                c->ei_delay = 1;
                break;
            }
            break;
        case 4: { /* CALL cc,nn */
            uint8_t lo = rd(c, c->pc++);
            uint8_t hi = rd(c, c->pc);
            c->wz = (uint16_t)(lo | (hi << 8));
            if (cond(c, y)) {
                cyc(c, c->pc, 1);
                c->pc++;
                push16(c, c->pc);
                c->pc = c->wz;
            } else {
                c->pc++;
            }
            break;
        }
        case 5:
            if (!q) { /* PUSH rr */
                cyc(c, ir(c), 1);
                push16(c, p == 3 ? c->af : *r16p(c, p, mode));
            } else { /* CALL nn */
                uint8_t lo = rd(c, c->pc++);
                uint8_t hi = rd(c, c->pc);
                c->wz = (uint16_t)(lo | (hi << 8));
                cyc(c, c->pc, 1);
                c->pc++;
                push16(c, c->pc);
                c->pc = c->wz;
            }
            break;
        case 6: alu(c, y, rd(c, c->pc++)); break;
        default: /* RST */
            cyc(c, ir(c), 1);
            push16(c, c->pc);
            c->pc = c->wz = (uint16_t)(y * 8);
            break;
        }
        break;
    }
}

/* ------------------------------------------------------------- CB prefix */
static void exec_cb(Z80 *c) {
    uint8_t op = m1(c);
    unsigned x = op >> 6, y = (op >> 3) & 7, z = op & 7;
    if (z != 6) {
        uint8_t *r = r8p(c, z, 0);
        switch (x) {
        case 0: *r = rot(c, y, *r); break;
        case 1: bit_op(c, y, *r, *r); break;
        case 2: *r &= (uint8_t)~(1u << y); break;
        default: *r |= (uint8_t)(1u << y); break;
        }
    } else {
        uint16_t a = c->hl;
        uint8_t v = rd(c, a);
        cyc(c, a, 1);
        switch (x) {
        case 0: wr(c, a, rot(c, y, v)); break;
        case 1: bit_op(c, y, v, (uint8_t)(c->wz >> 8)); break;
        case 2: wr(c, a, (uint8_t)(v & ~(1u << y))); break;
        default: wr(c, a, (uint8_t)(v | (1u << y))); break;
        }
    }
}

/* DD CB d op / FD CB d op (prefix and CB already fetched) */
static void exec_ddcb(Z80 *c, int mode) {
    uint16_t pc = c->pc;
    int8_t d = (int8_t)rd(c, pc);
    c->wz = (uint16_t)((mode == 1 ? c->ix : c->iy) + d);
    pc++;
    uint8_t op = rd(c, pc);
    cyc1n(c, pc, 2);
    c->pc = (uint16_t)(pc + 1);

    unsigned x = op >> 6, y = (op >> 3) & 7, z = op & 7;
    uint16_t a = c->wz;
    uint8_t v = rd(c, a);
    cyc(c, a, 1);
    if (x == 1) {
        bit_op(c, y, v, (uint8_t)(a >> 8));
        return;
    }
    switch (x) {
    case 0: v = rot(c, y, v); break;
    case 2: v &= (uint8_t)~(1u << y); break;
    default: v |= (uint8_t)(1u << y); break;
    }
    wr(c, a, v);
    if (z != 6) *r8p(c, z, 0) = v;
}

/* ------------------------------------------------------------- ED prefix */
/* real-silicon flag fix-up for the repeating iterations of INxR/OTxR */
static void io_repeat_flags(Z80 *c, uint8_t data) {
    uint8_t f = (uint8_t)((RF & ~(FX | FY)) | ((c->pc >> 8) & (FX | FY)));
    uint8_t b = RB;
    if (f & FC) {
        f &= (uint8_t)~FH;
        if (data & 0x80) {
            f ^= (uint8_t)((even_par[(b - 1) & 7] ^ 1) << 2);
            if ((b & 0x0F) == 0x00) f |= FH;
        } else {
            f ^= (uint8_t)((even_par[(b + 1) & 7] ^ 1) << 2);
            if ((b & 0x0F) == 0x0F) f |= FH;
        }
    } else {
        f ^= (uint8_t)((even_par[b & 7] ^ 1) << 2);
    }
    SETF(f);
}

static void block_op(Z80 *c, unsigned y, unsigned z) {
    int dec = y & 1;           /* 0: I variants, 1: D variants */
    int rep = y >= 6;          /* repeating variants */
    uint16_t step = dec ? (uint16_t)-1 : (uint16_t)1;
    switch (z) {
    case 0: { /* LDI/LDD/LDIR/LDDR */
        uint8_t v = rd(c, c->hl);
        wr(c, c->de, v);
        cyc1n(c, c->de, 2);
        c->bc--;
        uint8_t n = (uint8_t)(v + RA);
        SETF((RF & (FC | FZ | FS)) | (c->bc ? FP : 0) | (n & FX) | ((n & 0x02) ? FY : 0));
        if (rep && c->bc) {
            cyc1n(c, c->de, 5);
            c->pc = (uint16_t)(c->pc - 2);
            c->wz = (uint16_t)(c->pc + 1);
            if (c->block_quirks) SETF((RF & ~(FX | FY)) | ((c->pc >> 8) & (FX | FY)));
        }
        c->hl += step;
        c->de += step;
        break;
    }
    case 1: { /* CPI/CPD/CPIR/CPDR */
        uint8_t v = rd(c, c->hl);
        uint8_t res = (uint8_t)(RA - v);
        uint8_t hf = ((RA & 0x0F) < (v & 0x0F)) ? FH : 0;
        cyc1n(c, c->hl, 5);
        c->bc--;
        uint8_t f = (uint8_t)((RF & FC) | FN | (c->bc ? FP : 0) | hf | (res ? 0 : FZ) | (res & FS));
        uint8_t t = hf ? (uint8_t)(res - 1) : res;
        f |= (uint8_t)((t & FX) | ((t & 0x02) ? FY : 0));
        SETF(f);
        if (rep && (RF & (FP | FZ)) == FP) {
            cyc1n(c, c->hl, 5);
            c->pc = (uint16_t)(c->pc - 2);
            c->wz = (uint16_t)(c->pc + 1);
            if (c->block_quirks) SETF((RF & ~(FX | FY)) | ((c->pc >> 8) & (FX | FY)));
        } else {
            c->wz += step;
        }
        c->hl += step;
        break;
    }
    case 2: { /* INI/IND/INIR/INDR */
        cyc(c, ir(c), 1);
        uint8_t v = io_in(c, c->bc);
        wr(c, c->hl, v);
        c->wz = (uint16_t)(c->bc + step);
        RB--;
        uint8_t k = (uint8_t)(v + (uint8_t)(RC + step));
        SETF(((v & 0x80) ? FN : 0) | ((k < v) ? (FH | FC) : 0) | (even_par[(k & 7) ^ RB] ? FP : 0) | sz53(RB));
        if (rep && RB) {
            cyc1n(c, c->hl, 5);
            c->pc = (uint16_t)(c->pc - 2);
            if (c->block_quirks) { io_repeat_flags(c, v); c->wz = (uint16_t)(c->pc + 1); }
        }
        c->hl += step;
        break;
    }
    default: { /* OUTI/OUTD/OTIR/OTDR */
        cyc(c, ir(c), 1);
        uint8_t v = rd(c, c->hl);
        RB--;
        c->wz = (uint16_t)(c->bc + step);
        io_out(c, c->bc, v);
        c->hl += step;
        uint8_t k = (uint8_t)(v + RL);
        SETF(((v & 0x80) ? FN : 0) | ((k < v) ? (FH | FC) : 0) | (even_par[(k & 7) ^ RB] ? FP : 0) | sz53(RB));
        if (rep && RB) {
            cyc1n(c, c->bc, 5);
            c->pc = (uint16_t)(c->pc - 2);
            if (c->block_quirks) { io_repeat_flags(c, v); c->wz = (uint16_t)(c->pc + 1); }
        }
        break;
    }
    }
}

static void exec_ed(Z80 *c) {
    uint8_t op = m1(c);
    unsigned x = op >> 6, y = (op >> 3) & 7, z = op & 7, p = y >> 1, q = y & 1;
    if (x == 2) {
        if (y >= 4 && z <= 3) block_op(c, y, z);
        return; /* otherwise NOP */
    }
    if (x != 1) return; /* NOP */
    switch (z) {
    case 0: { /* IN r,(C) */
        uint8_t v = io_in(c, c->bc);
        c->wz = (uint16_t)(c->bc + 1);
        SETF((RF & FC) | sz53p(v));
        if (y != 6) *r8p(c, y, 0) = v;
        break;
    }
    case 1: /* OUT (C),r */
        io_out(c, c->bc, y == 6 ? 0 : *r8p(c, y, 0));
        c->wz = (uint16_t)(c->bc + 1);
        break;
    case 2: { /* SBC/ADC HL,rr */
        cyc1n(c, ir(c), 7);
        uint16_t v = *r16p(c, p, 0);
        if (!q) sbc16(c, v); else adc16(c, v);
        break;
    }
    case 3: { /* LD (nn),rr / LD rr,(nn) */
        uint16_t nn = rd(c, c->pc++);
        nn |= (uint16_t)(rd(c, c->pc++) << 8);
        uint16_t *rr = r16p(c, p, 0);
        if (!q) {
            wr(c, nn, (uint8_t)*rr);
            c->wz = (uint16_t)(nn + 1);
            wr(c, c->wz, (uint8_t)(*rr >> 8));
        } else {
            uint8_t lo = rd(c, nn);
            c->wz = (uint16_t)(nn + 1);
            uint8_t hi = rd(c, c->wz);
            *rr = (uint16_t)(lo | (hi << 8));
        }
        break;
    }
    case 4: { /* NEG */
        uint8_t v = RA;
        RA = 0;
        sub8(c, v, 0);
        break;
    }
    case 5: /* RETN / RETI */
        c->iff1 = c->iff2;
        c->pc = pop16(c);
        c->wz = c->pc;
        break;
    case 6: { /* IM */
        static const uint8_t modes[8] = { 0, 0, 1, 2, 0, 0, 1, 2 };
        c->im = modes[y];
        break;
    }
    default: /* z == 7 */
        switch (y) {
        case 0: cyc(c, ir(c), 1); c->i = RA; break;
        case 1: cyc(c, ir(c), 1); c->r = RA; break;
        case 2: case 3: {
            cyc(c, ir(c), 1);
            uint8_t v = (y == 2) ? c->i : c->r;
            RA = v;
            SETF((RF & FC) | sz53(v) | (c->iff2 ? FP : 0));
            c->iff2_read = 1;
            break;
        }
        case 4: case 5: { /* RRD / RLD */
            uint16_t a = c->hl;
            uint8_t v = rd(c, a);
            cyc1n(c, a, 4);
            uint8_t nv;
            if (y == 4) { nv = (uint8_t)((RA << 4) | (v >> 4)); RA = (uint8_t)((RA & 0xF0) | (v & 0x0F)); }
            else        { nv = (uint8_t)((v << 4) | (RA & 0x0F)); RA = (uint8_t)((RA & 0xF0) | (v >> 4)); }
            wr(c, a, nv);
            SETF((RF & FC) | sz53p(RA));
            c->wz = (uint16_t)(a + 1);
            break;
        }
        default: break; /* NOP */
        }
        break;
    }
}

/* ------------------------------------------------------ interrupts / step */
static void do_nmi(Z80 *c) {
    if (c->halted) { c->halted = 0; c->pc++; }
    c->iff1 = 0;
    inc_r(c);
    c->tstates += 5;
    push16(c, c->pc);
    c->pc = c->wz = 0x0066;
    c->q = 0;
}

static void do_int(Z80 *c, int ld_air) {
    if (ld_air) RF &= (uint8_t)~FP; /* NMOS: IFF2 would already read as 0 */
    if (c->halted) { c->halted = 0; c->pc++; }
    c->iff1 = c->iff2 = 0;
    inc_r(c);
    c->tstates += 7;
    push16(c, c->pc);
    switch (c->im) {
    case 2: {
        uint16_t vec = (uint16_t)((c->i << 8) | c->data_bus);
        uint8_t lo = rd(c, vec);
        uint8_t hi = rd(c, (uint16_t)(vec + 1));
        c->pc = (uint16_t)(lo | (hi << 8));
        break;
    }
    case 0:
        c->pc = ((c->data_bus & 0xC7) == 0xC7) ? (uint16_t)(c->data_bus & 0x38) : 0x0038;
        break;
    default:
        c->pc = 0x0038;
        break;
    }
    c->wz = c->pc;
    c->q = 0;
}

uint32_t z80_step(Z80 *c) {
    uint32_t t0 = c->tstates;
    int blocked = c->ei_delay;
    int ld_air = c->iff2_read;
    c->ei_delay = 0;
    c->iff2_read = 0;

    if (c->nmi_pending) {
        c->nmi_pending = 0;
        do_nmi(c);
        return c->tstates - t0;
    }
    if (c->int_line && c->iff1 && !blocked) {
        do_int(c, ld_air);
        return c->tstates - t0;
    }

    uint8_t last_q = c->q;
    c->q = 0;

    if (c->halted) {
        (void)m1_at(c, c->pc); /* NOP-equivalent M1 on the HALT opcode */
        return c->tstates - t0;
    }

    int mode = 0;
    uint8_t op = m1(c);
    while (op == 0xDD || op == 0xFD) {
        mode = (op == 0xDD) ? 1 : 2;
        op = m1(c);
    }
    if (op == 0xED) {
        exec_ed(c);
    } else if (op == 0xCB) {
        if (mode) {
            exec_ddcb(c, mode);
        } else {
            exec_cb(c);
        }
    } else {
        exec_main(c, op, mode, last_q);
    }
    return c->tstates - t0;
}

uint32_t z80_run(Z80 *c, uint32_t limit) {
    uint32_t n = 0;
    while (c->tstates < limit) {
        z80_step(c);
        n++;
    }
    return n;
}

/* --------------------------------------------------------------- control */
void z80_reset(Z80 *c) {
    c->af = 0xFFFF;
    c->sp = 0xFFFF;
    c->pc = 0;
    c->i = c->r = 0;
    c->iff1 = c->iff2 = 0;
    c->im = 0;
    c->halted = 0;
    c->q = 0;
    c->ei_delay = 0;
    c->nmi_pending = 0;
    c->iff2_read = 0;
}

void z80_init(Z80 *c, const Z80Bus *bus) {
    memset(c, 0, sizeof *c);
    if (bus) c->bus = *bus;
    c->data_bus = 0xFF;
    c->block_quirks = 1;
    z80_reset(c);
}

void z80_set_int(Z80 *c, int asserted) { c->int_line = asserted ? 1 : 0; }
void z80_nmi(Z80 *c) { c->nmi_pending = 1; }
