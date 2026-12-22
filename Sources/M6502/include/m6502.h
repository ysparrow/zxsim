/*
 * m6502.h - cycle-exact Ricoh 2A03 CPU core (NMOS 6502 without decimal mode).
 * CONTRACT HEADER.
 *
 * Timing model: every CPU cycle is exactly one bus callback, `read` or `write`,
 * dummy accesses included, in hardware order. The machine advances its clocks
 * (PPU, APU, mapper, DMA stalls) inside the callback. The core keeps no other
 * notion of time than `cycles`, which it increments once per callback BEFORE
 * calling it. DMA cycles stolen by the machine inside `read` are not counted
 * by the core.
 *
 * Interrupts: the machine sets nmi_line / irq_line (1 = asserted) at any time,
 * normally inside a callback. The core samples both lines at the end of every
 * callback: NMI is edge-detected and latched, IRQ is level-detected and masked
 * with the I flag. An instruction acts on the state sampled at the end of its
 * second-to-last cycle; CLI/SEI/PLP therefore delay the effect of I by one
 * instruction and taken branches without a page crossing show the well-known
 * polling quirk. An interrupt sequence takes 7 cycles, and an NMI that arrives
 * early enough hijacks the vector of BRK or IRQ.
 *
 * All 256 opcodes are implemented: official, stable unofficial, the unstable
 * ones (SHA, SHX, SHY, TAS, LAS, ANE, LXA) with commonly observed behaviour
 * (magic constant 0xEE for ANE, 0xFF for LXA), and KIL, which sets `jammed`.
 * D is stored but ADC/SBC ignore it. No globals: instances may coexist.
 */
#ifndef M6502_H
#define M6502_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct M6502Bus {
    void *ctx;
    uint8_t (*read)(void *ctx, uint16_t addr);
    void    (*write)(void *ctx, uint16_t addr, uint8_t value);
} M6502Bus;

enum { M6502_C = 1, M6502_Z = 2, M6502_I = 4, M6502_D = 8, M6502_B = 16,
       M6502_U = 32, M6502_V = 64, M6502_N = 128 };

/* The structure is plain data: a state save stores all fields except `bus`. */
typedef struct M6502 {
    uint16_t pc;
    uint8_t  a, x, y, s;
    uint8_t  p;             /* B is always 0 and U always 1 here */
    uint8_t  jammed;        /* a KIL opcode ran; every step is then one read */
    uint8_t  nmi_line, irq_line;     /* inputs, 1 = asserted */
    uint8_t  nmi_prev;      /* line level at the last sample (edge detector) */
    uint8_t  nmi_pending;   /* latched edge */
    uint8_t  poll_nmi, poll_irq;     /* sampled at the end of the last cycle */
    uint8_t  take_int;      /* decided at the poll point: service before the next opcode */
    uint64_t cycles;
    M6502Bus bus;
} M6502;

/* Clears everything except `bus`; registers get their power-on values. */
void m6502_init(M6502 *c);
/* The 7-cycle reset sequence: S -= 3 (reads only), I set, PC from 0xFFFC. */
void m6502_reset(M6502 *c);
/* Runs one instruction, or one interrupt sequence. Returns the cycles used. */
int  m6502_step(M6502 *c);

#ifdef __cplusplus
}
#endif
#endif
