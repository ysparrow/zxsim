/*
 * z80.h - cycle-exact Z80 core. CONTRACT HEADER: other modules depend on it.
 *
 * ===========================================================================
 * Timing model (Fuse-style)
 * ===========================================================================
 *  - cpu->tstates counts T-states within the current frame; the machine
 *    subtracts the frame length at frame end.
 *  - Every instruction performs its bus cycles in the exact order and with the
 *    exact lengths of the Fuse core (the "z80 timings" of the ZX Spectrum
 *    contended-memory documentation).  For a cycle on address A the CPU does
 *
 *        tstates += bus.mem_delay(ctx, A, tstates);   (if mem_delay != NULL)
 *        tstates += <cycle length>;
 *
 *    mem_delay is therefore called with the T-state at which the cycle WOULD
 *    start without contention, and returns the number of wait states to add.
 *    It is called for EVERY memory-type cycle (including the internal
 *    "no MREQ" 1-T cycles that put IR, PC, HL, DE, BC or SP on the address
 *    bus), so it must itself decide whether A is contended (0x4000-0x7FFF on a
 *    48K) and return 0 otherwise.
 *
 *  - Memory callback invocation time ("the moment of the access").  Fuse
 *    convention: the callback is invoked AFTER the cycle has elapsed, i.e.
 *    with cpu->tstates == (cycle start + contention delay + cycle length):
 *        fetch  (M1 opcode, 4 T)  : tstates = start + delay + 4
 *        read   (3 T)             : tstates = start + delay + 3
 *        write  (3 T)             : tstates = start + delay + 3
 *    where `start` is the value of tstates when the cycle began.  A machine
 *    that needs the beam position of a screen write should use the value of
 *    cpu->tstates seen inside the write callback.
 *    cpu->pc / cpu->r etc. are not guaranteed to be updated inside callbacks.
 *    Memory callbacks other than M1 are plain reads/writes; the extra
 *    operand reads of DDCB/FDCB (displacement, opcode) use `read`, not `fetch`.
 *    If `fetch` is NULL, `read` is used for opcode fetches.
 *
 *  - I/O cycles (IN/OUT) follow Fuse as well.  Contended-ness of a port uses
 *    the 48K rule: "high byte contended" == (port & 0xC000) == 0x4000, and
 *    "ULA port" == (port & 1) == 0.  The CPU implements the 4-T pattern itself:
 *       high N, low 0: N:1 C:3      high C, low 0: C:1 C:3
 *       high N, low 1: N:4          high C, low 1: C:1 C:1 C:1 C:1
 *    where "C:k" means: tstates += mem_delay(ctx, A, tstates); tstates += k.
 *    For the contention queries of I/O cycles the address passed to mem_delay
 *    is the port itself when its high byte is in 0x40..0x7F, and otherwise
 *    (ULA port, high byte not contended: the "C:3" phase) 0x4000 | (port&0x3FFF),
 *    so that an ordinary "is this address contended" callback works unchanged.
 *    The in/out callbacks are invoked after the FIRST phase of the I/O cycle
 *    (after its contention delay and 1 T):
 *        in/out: tstates = start + [delay if high contended] + 1
 *    followed by the remaining 3 T (with their contention).  A floating-bus
 *    implementation should therefore use cpu->tstates inside the `in`
 *    callback as the sampling time.  I/O instructions' total T-states
 *    are 4 (IN A,(n) / OUT (n),A: 4+3+4 = 11; IN r,(C): 12; INI: 16 ...).
 *
 *  - Interrupts: INT is level-triggered (z80_set_int) and sampled at
 *    instruction boundaries (not after EI, and never between a DD/FD/ED/CB
 *    prefix and its opcode: prefixes execute as part of one z80_step).
 *    Acceptance costs (Fuse): IM0 (assumes RST 38 on the bus) and IM1: 13 T
 *    (7 T acknowledge M1 + 2 pushes), IM2: 19 T (+ 2 vector reads from
 *    (I<<8)|cpu->data_bus).  The 7-T acknowledge cycle is not contended.
 *    NMI: 11 T (5 + 2 pushes), jumps to 0x0066, IFF1 cleared, IFF2 kept.
 *    Accepting an interrupt while halted leaves HALT (the pushed PC is the
 *    address after the HALT instruction).
 *
 *  - HALT: while halted, PC stays on the HALT opcode (Fuse convention: PC is
 *    "backed up" by the HALT instruction) and every z80_step performs one
 *    NOP-equivalent M1 cycle on that address (4 T, R incremented, `fetch`
 *    callback invoked, value ignored).
 *
 *  - IM0: if cpu->data_bus is an RST opcode (0xC7|n<<3) that RST is executed;
 *    anything else (including the default 0xFF-pulled-up bus) is RST 38.
 *  - IM2: vector byte is cpu->data_bus (0xFF on a bare Spectrum).
 *
 *  - All instructions are emulated, documented and undocumented: X/Y flags
 *    (bits 3/5), MEMPTR/WZ, SCF/CCF Q quirk, DD/FD prefix chains, DDCB/FDCB
 *    register-copy forms, SLL, ED mirrors, OUT (C),0, IN F,(C).  NMOS Z80
 *    behaviour (LD A,I/R interrupted => P flag reset).
 *  - No globals: any number of Z80 instances may coexist.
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
    /* Register pairs; high byte = first letter (A of AF, B of BC, ...).
     * NB: the first eight 16-bit fields must stay in this order (the core
     * addresses the 8-bit halves by byte offset). */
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

    /* --- additions (appended; existing fields above are unchanged) --- */
    uint8_t  iff2_read;       /* last instruction was LD A,I / LD A,R */
    /* 1 (default, set by z80_init): real-silicon X/Y (and for INxR/OTxR also
     * H/P) flag behaviour on the repeating iterations of LDIR/LDDR/CPIR/CPDR/
     * INIR/INDR/OTIR/OTDR; MEMPTR = PC+1 on the repeating iterations of
     * INIR/INDR/OTIR/OTDR (checked by z80memptr). 0: plain behaviour as in
     * Fuse (used to run the FUSE test vectors, which do not model it). */
    uint8_t  block_quirks;
} Z80;

/* Initialise a CPU (zeroes everything, installs the bus, power-on reset). */
void     z80_init(Z80 *cpu, const Z80Bus *bus);
/* Reset: PC=0, I=R=0, IFF1=IFF2=0, IM=0, not halted, AF=SP=0xFFFF.
 * Other registers, tstates and the bus are left untouched. */
void     z80_reset(Z80 *cpu);
/* Execute one instruction, or accept a pending NMI/INT. Returns T-states used.
 * While halted, executes one NOP-equivalent M1 (4 T) per call. */
uint32_t z80_step(Z80 *cpu);
/* Call z80_step until cpu->tstates >= limit (instruction granularity: the
 * last instruction may overshoot). Returns the number of steps executed. */
uint32_t z80_run(Z80 *cpu, uint32_t limit);
void     z80_set_int(Z80 *cpu, int asserted);
void     z80_nmi(Z80 *cpu);

#ifdef __cplusplus
}
#endif
#endif
