/*
 * z80.h - cycle-exact Z80 core. CONTRACT HEADER: other modules depend on it.
 *
 * Timing model (Fuse-style):
 *  - cpu->tstates counts T-states within the current frame; the machine
 *    subtracts the frame length at frame end.
 *  - The CPU performs every bus cycle with the documented per-instruction
 *    sequence of contended cycles (see the Fuse "z80 timings" / "ULA
 *    contention" documentation). Before each cycle on address A that may be
 *    contended, the CPU adds bus.mem_delay(ctx, A, cpu->tstates) to
 *    cpu->tstates, then adds the cycle length.
 *  - Callbacks are invoked with cpu->tstates set to the moment of the actual
 *    access, so the machine can read cpu->tstates (via ctx) to sync the
 *    beam renderer, floating bus, beeper, etc. The exact convention (which
 *    T-state of the cycle) must be documented below by the implementation.
 *  - I/O contention: the CPU implements the 48K ULA I/O pattern itself
 *    (high byte "contended" = mem_delay(port) applies; low bit 0 = ULA port):
 *       high N, low 0: N:1 C:3      high C, low 0: C:1 C:3
 *       high N, low 1: N:4          high C, low 1: C:1 C:1 C:1 C:1
 *  - INT is level-triggered (z80_set_int) and sampled at instruction
 *    boundaries (not after EI or a DD/FD prefix). In IM2 the vector byte is
 *    cpu->data_bus (0xFF on a bare Spectrum).
 */
#ifndef Z80_H
#define Z80_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Z80Bus {
    void *ctx;
    /* M1 opcode fetch (lets the machine page ROMs on M1, e.g. TR-DOS). */
    uint8_t  (*fetch)(void *ctx, uint16_t addr);
    uint8_t  (*read)(void *ctx, uint16_t addr);
    void     (*write)(void *ctx, uint16_t addr, uint8_t value);
    uint8_t  (*in)(void *ctx, uint16_t port);
    void     (*out)(void *ctx, uint16_t port, uint8_t value);
    /* Extra delay for a cycle on `addr` starting at `tstate`. NULL = none. */
    uint32_t (*mem_delay)(void *ctx, uint16_t addr, uint32_t tstate);
} Z80Bus;

typedef struct Z80 {
    /* Register pairs; high byte = first letter (A of AF, B of BC, ...). */
    uint16_t af, bc, de, hl;
    uint16_t af_, bc_, de_, hl_;
    uint16_t ix, iy, sp, pc;
    uint16_t wz;              /* MEMPTR */
    uint8_t  i, r;            /* r: full 8 bits incl. bit 7 */
    uint8_t  iff1, iff2, im;  /* im: 0, 1, 2 */
    uint8_t  halted;
    uint8_t  q;               /* flags-changed latch for SCF/CCF X/Y quirk */
    uint8_t  int_line;        /* INT input level (1 = asserted) */
    uint8_t  nmi_pending;
    uint8_t  ei_delay;        /* 1 right after EI: block INT for one instr */
    uint8_t  data_bus;        /* value read during IM0/IM2 INTACK, default 0xFF */
    uint32_t tstates;
    Z80Bus   bus;
} Z80;

void     z80_init(Z80 *cpu, const Z80Bus *bus);
void     z80_reset(Z80 *cpu);
/* Execute one instruction, or accept a pending NMI/INT. Returns T-states used.
 * While halted, executes one NOP-equivalent M1 (4 T) per call. */
uint32_t z80_step(Z80 *cpu);
void     z80_set_int(Z80 *cpu, int asserted);
void     z80_nmi(Z80 *cpu);

#ifdef __cplusplus
}
#endif
#endif
