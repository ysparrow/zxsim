/*
 * nes_internal.h - private structures of the NES machine.
 *
 * Everything that changes while the machine runs is plain data in fixed-width
 * fields, so that save states can serialise it exactly. The only pointers are
 * the cartridge memories, the mapper ops table and the CPU bus.
 *
 *   machine.c    CPU bus, clocks, controllers, public API
 *   ppu.c        2C02 / 2C07 / Dendy PPU
 *   apu.c        APU: channels, frame counter, mixer, resampler
 *   dma.c        OAM and DMC DMA
 *   cart.c       image parsing, default mapper behaviour, bank helpers
 *   mappers.c    mapper number -> ops table
 *   mapperNNN.c  one file per mapper family
 *   colour.c     composite signal and palette
 *   state.c      save states (.nesstate)
 */
#ifndef NES_INTERNAL_H
#define NES_INTERNAL_H

#include "nesmachine.h"
#include "nesdebug.h"
#include "m6502.h"
#include "zxser.h"

/* ------------------------------------------------------------------ region */
typedef struct NESTiming {
    uint8_t  cpu_clocks;        /* master clocks per CPU cycle */
    uint8_t  ppu_clocks;        /* master clocks per PPU dot */
    uint16_t lines;             /* scanlines per frame */
    uint16_t vbl_line;          /* the vblank flag rises at dot 1 of this line */
    uint32_t cpu_hz_num;        /* CPU frequency = num / den Hz, exactly */
    uint32_t cpu_hz_den;
} NESTiming;
const NESTiming *nes_timing(NESRegion r);

/* --------------------------------------------------------------- cartridge */
typedef struct NESCart NESCart;

/* Flags of a PPU access, for ppu_read/ppu_write. */
enum {
    NES_PPU_BG     = 1,         /* background fetch */
    NES_PPU_SPRITE = 2,         /* sprite-phase fetch (dots 257-320) */
    NES_PPU_CPU    = 4,         /* $2007 */
    NES_PPU_TALL   = 8          /* sprites are 8x16 */
};

typedef enum { NES_MIRROR_H, NES_MIRROR_V, NES_MIRROR_A, NES_MIRROR_B, NES_MIRROR_FOUR } NESMirroring;

typedef struct NESMapperOps {
    uint16_t mapper;
    /* Power on: registers and bank maps. Called after the cart helpers have
     * set up the defaults (first 32K of PRG, 8K of CHR, header mirroring). */
    void    (*init)(NESCart *c);
    void    (*reset)(NESCart *c);                                   /* may be NULL */
    /* $4020-$FFFF. open_bus is what an unmapped address reads as. */
    uint8_t (*cpu_read)(NESCart *c, uint16_t addr, uint8_t open_bus);
    uint8_t (*cpu_peek)(const NESCart *c, uint16_t addr);           /* no side effects */
    /* cycle = CPU cycle number of this write. */
    void    (*cpu_write)(NESCart *c, uint16_t addr, uint8_t value, uint64_t cycle);
    /* Writes below $4020, which a mapper can watch (MMC5). May be NULL. */
    void    (*cpu_snoop)(NESCart *c, uint16_t addr, uint8_t value);
    /* The PPU address bus changed; dot counts PPU dots since power-on. May be NULL. */
    void    (*ppu_addr)(NESCart *c, uint16_t addr, uint64_t dot);
    /* $0000-$3EFF, nametables included. */
    uint8_t (*ppu_read)(NESCart *c, uint16_t addr, unsigned flags);
    void    (*ppu_write)(NESCart *c, uint16_t addr, uint8_t value, unsigned flags);
    void    (*cpu_clock)(NESCart *c);                               /* once per CPU cycle; may be NULL */
    /* Mapper registers only; the generic cart fields are saved by state.c. May be NULL. */
    void    (*save)(const NESCart *c, ZXW *w);
    int     (*load)(NESCart *c, ZXR *r);
    /* $0000-$3EFF for the debugger, no side effects. NULL = chr_map / nt_map. */
    uint8_t (*ppu_peek)(const NESCart *c, uint16_t addr);
} NESMapperOps;

struct NESCart {
    const NESMapperOps *ops;
    NESCartInfo info;

    /* Memories (owned). Sizes are padded to whole banks: PRG and CHR to 8K. */
    uint8_t *prg, *chr_rom, *chr_ram, *prg_ram;
    uint8_t *chr;               /* chr_rom if present, else chr_ram */
    uint32_t prg_size, chr_size, chr_ram_size, prg_ram_size;
    uint32_t battery_offset, battery_size;       /* within prg_ram */
    uint8_t  chr_writable;
    uint8_t  has_trainer, trainer[512];          /* copied to $7000 at power on */
    uint8_t  header_mirroring;  /* NESMirroring from the header */

    /* State. */
    uint32_t prg_map[4];        /* offsets of the 8K pages at $8000/$A000/$C000/$E000 */
    uint32_t chr_map[8];        /* offsets of the 1K pages at PPU $0000-$1FFF */
    uint32_t ram_map;           /* offset of the 8K page at $6000 */
    uint16_t nt_map[4];         /* offsets into vram of the four nametables */
    uint8_t  ram_enabled, ram_writable;
    uint8_t  irq;               /* 1 = the mapper asserts the CPU IRQ line */
    uint8_t  battery_dirty;
    uint8_t  vram[0x1000];      /* console nametable RAM, plus 2K for four-screen */
    union {
        struct { uint8_t shift, count, control, chr0, chr1, prg; uint64_t last_write; } mmc1;
        struct { uint8_t latch, extra; } simple;
        struct {
            uint8_t select, r[8], mirror, protect, latch, counter, reload, enable;
            uint8_t a12, low;       /* A12 level; M2 falling edges seen while low */
        } mmc3;                     /* 4 and 206 */
        struct { uint8_t prg, chr[4], mirror, latch[2]; } mmc2;          /* 9 and 10 */
        struct {
            uint8_t cmd, chr[8], prg[4], mirror, irq_ctl;
            uint16_t counter;
        } fme7;
        struct {
            uint8_t  prg_mode, chr_mode, protect1, protect2, exram_mode, nt_map, fill_tile, fill_colour;
            uint8_t  ram_bank, prg[4], chr_high, chr_last_b, mult_a, mult_b;
            uint16_t chr[12];                       /* 8 sprite (A), 4 background (B) */
            uint8_t  split_ctl, split_scroll, split_bank, irq_target, irq_enable, irq_pending;
            /* what the chip infers from watching the PPU bus */
            uint8_t  in_frame, scanline, detect, matches, idle;
            uint8_t  after_sprites, column, split_line, split_y, in_split, ex_byte, after_nt;
            uint16_t last_addr;
            uint8_t  ram_slot;                      /* bit n: PRG slot n is RAM (derived) */
            uint8_t  exram[0x400];
        } mmc5;
    } reg;
};

/* Parses `data` (.nes or .zip) into *c. Returns 1 or 0 with err set; c must be
 * zeroed and is left freed on failure. info_only skips the mapper check. */
int  nes_cart_load(NESCart *c, const uint8_t *data, size_t len, const char *filename,
                   int info_only, char *err, size_t errlen);
void nes_cart_free(NESCart *c);
/* CRC-32 (the zlib one), continued from `crc`; start with 0. */
uint32_t nes_crc32(uint32_t crc, const uint8_t *p, size_t n);
/* Power on: RAM cleared (battery RAM kept), default maps, then ops->init. */
void nes_cart_power(NESCart *c);

/* Bank helpers. A negative bank counts from the end; all are reduced modulo the size. */
void nes_cart_prg8(NESCart *c, int slot, int bank);         /* slot 0..3 */
void nes_cart_prg16(NESCart *c, int slot, int bank);        /* slot 0..1 */
void nes_cart_prg32(NESCart *c, int bank);
void nes_cart_chr1(NESCart *c, int slot, int bank);         /* slot 0..7 */
void nes_cart_chr4(NESCart *c, int slot, int bank);         /* slot 0..1 */
void nes_cart_chr8(NESCart *c, int bank);
void nes_cart_mirror(NESCart *c, NESMirroring m);

/* Default behaviour, usable directly in an ops table. */
uint8_t nes_cart_cpu_read(NESCart *c, uint16_t addr, uint8_t open_bus);
uint8_t nes_cart_cpu_peek(const NESCart *c, uint16_t addr);
void    nes_cart_cpu_write(NESCart *c, uint16_t addr, uint8_t value, uint64_t cycle);
uint8_t nes_cart_ppu_read(NESCart *c, uint16_t addr, unsigned flags);
void    nes_cart_ppu_write(NESCart *c, uint16_t addr, uint8_t value, unsigned flags);
void    nes_cart_ram_write(NESCart *c, uint16_t addr, uint8_t value);    /* $6000-$7FFF */

const NESMapperOps *nes_mapper_find(int mapper);            /* NULL if unsupported */
extern const NESMapperOps nes_mapper000, nes_mapper001, nes_mapper002, nes_mapper003, nes_mapper004,
    nes_mapper005, nes_mapper007, nes_mapper009, nes_mapper010, nes_mapper011, nes_mapper066, nes_mapper069,
    nes_mapper071, nes_mapper206;

/* --------------------------------------------------------------------- PPU */
typedef struct NESPpu {
    uint64_t dots;              /* dots executed since power-on */
    int16_t  scanline, dot;     /* the last dot executed */
    uint8_t  ctrl, mask, status, oam_addr;
    uint8_t  x, w;              /* fine X, write toggle */
    uint16_t v, t;
    uint16_t v_next;            /* $2006 value on its way into v */
    uint8_t  v_delay;           /* dots until it arrives, 0 = none */
    uint8_t  rendering;         /* show-bg or show-sprites, one dot late */
    uint8_t  warm;              /* 0 from reset to the first pre-render line: $2000/1/5/6 ignored */
    uint8_t  odd;               /* odd frame */
    uint8_t  suppress_vbl;
    uint8_t  read_buffer;
    uint8_t  latch;             /* I/O data latch (PPU open bus) */
    uint32_t latch_stamp[8];    /* frame in which each latch bit was last driven */
    uint32_t frames;
    uint16_t bus;               /* address bus */

    /* background pipeline */
    uint8_t  nt_byte, at_bits, lo_byte, hi_byte;
    uint16_t bg_lo, bg_hi, at_lo, at_hi;

    /* sprites */
    uint8_t  oam_latch;
    uint8_t  sec_index, copy, eval_done, zero_next, zero_line;
    uint8_t  spr_count;                      /* sprites on the line being drawn */
    uint8_t  spr_lo[8], spr_hi[8], spr_attr[8], spr_x[8];
    uint8_t  oam[256], sec[32], palette[32];

    /* Built from spr_* (nes_ppu_build_sprites) at the end of the fetches. Per x:
     * 0 = clear, else palette index 16-31, +32 behind the background,
     * +64 sprite 0. */
    uint8_t  spr_line[NES_SCREEN_W];

    uint8_t  frame_done;        /* set when line 239 is complete */
    uint8_t  frame_phase;       /* subcarrier phase of dot (0,0) of this frame */
    uint8_t  done_phase;        /* ... of the last completed frame */
} NESPpu;

void    nes_ppu_power(NESMachine *m);
void    nes_ppu_reset(NESMachine *m);
/* Rebuilds spr_line from spr_*. */
void    nes_ppu_build_sprites(NESPpu *p);
void    nes_ppu_tick(NESMachine *m);                                   /* one dot */
uint8_t nes_ppu_read(NESMachine *m, uint16_t addr);                    /* $2000-$2007 */
void    nes_ppu_write(NESMachine *m, uint16_t addr, uint8_t value);
static inline int nes_ppu_nmi(const NESPpu *p) { return (p->status & p->ctrl & 0x80) != 0; }

/* --------------------------------------------------------------------- APU */
#define NES_APU_MAX_PENDING 16384
#define NES_APU_TAPS        24
#define NES_APU_PHASES      64
#define NES_APU_RING        32               /* power of two >= NES_APU_TAPS */

typedef struct NESEnvelope { uint8_t reg, start, divider, decay; } NESEnvelope;   /* reg: $4000/$400C */

typedef struct NESPulse {
    NESEnvelope env;            /* bits 6-7 duty, 5 halt/loop, 4 constant, 0-3 volume */
    uint8_t  sweep, sweep_divider, sweep_reload;
    uint8_t  step, length;
    uint16_t period;
    uint64_t next;              /* cycle of the next timer expiry */
} NESPulse;

typedef struct NESTriangle {
    uint8_t  linear_reg, linear, reload, step, length;
    uint16_t period;
    uint64_t next;
} NESTriangle;

typedef struct NESNoise {
    NESEnvelope env;
    uint8_t  mode, period, length;           /* period: table index */
    uint16_t lfsr;
    uint64_t next;
} NESNoise;

typedef struct NESDmc {
    uint8_t  irq_enabled, loop, rate, level;
    uint8_t  shift, bits, silence, buffer, buffer_full;
    uint8_t  disable_delay;     /* cycles until a $4015 disable takes effect */
    uint8_t  abort;             /* the pending DMA is cut off after its halt */
    uint16_t sample_addr, sample_length, remaining;
    uint64_t next;
    uint64_t ready;             /* first cycle a newly started sample may fetch */
    uint64_t ended;             /* when the last byte of a sample arrived */
} NESDmc;

typedef struct NESApu {
    NESRegion region;
    int       rate;                          /* output sample rate */
    uint32_t  cpu_hz_num, cpu_hz_den;
    uint64_t  sample_acc;                    /* resampling phase */
    uint32_t  pending;                       /* samples not yet read */
    uint8_t   frame_irq, dmc_irq;
    uint8_t   dmc_request;                   /* a DMC DMA is wanted */
    uint16_t  dmc_address;
    uint64_t  dmc_start;                     /* first cycle that may be its halt cycle */

    uint64_t  cycle;                         /* CPU cycles since power-on; even = "get" */
    /* Nothing but the resampler happens before this cycle. A channel that
     * cannot be heard is caught up only then. */
    uint64_t  event;
    NESPulse    pulse[2];
    NESTriangle tri;
    NESNoise    noise;
    NESDmc      dmc;
    uint8_t   enabled;                       /* $4015 bits 0-3 */
    uint8_t   length_clocked;                /* channels whose length counted this cycle */
    uint8_t   halt;                          /* the halt flags as the length counters see them */
    uint8_t   write_pending, load_pending;   /* halt/length writes of the last cycle */
    uint8_t   load_value[4];

    /* frame counter */
    uint64_t  frame_base, frame_next;        /* cycle of the sequencer reset and of its next step */
    uint8_t   frame_mode;                    /* $4017 as last written (bit 7: 5-step) */
    uint8_t   frame_active;                  /* 1 = the sequencer runs 5-step */
    uint8_t   frame_delay;                   /* cycles until a $4017 write takes effect */
    uint8_t   frame_irq_clear;               /* $4015 was read: clear at the next get cycle */

    /* output synthesis (all integers; levels are Q24) */
    uint32_t  mix_key;                       /* channel outputs behind `level` */
    int32_t   level;
    uint32_t  ring_pos;
    int64_t   ring[NES_APU_RING];            /* band-limited deltas, Q39 */
    int64_t   integ;                         /* Q39 */
    int64_t   hp1_in, hp1_out, hp2_out, lp_out;

    /* Derived from the output rate (nes_apu_set_rate); not part of a state. */
    int32_t   hp1_a, hp2_a, lp_b;                        /* Q30 */
    int32_t   kernel[NES_APU_PHASES][NES_APU_TAPS];      /* Q15, each row sums to 1 */

    /* Samples waiting for the front end; not part of a state. */
    uint32_t  out_head;
    float     out[NES_APU_MAX_PENDING];
} NESApu;

void    nes_apu_init(NESApu *a, NESRegion r, int rate);                /* power on */
void    nes_apu_reset(NESApu *a);
void    nes_apu_set_region(NESApu *a, NESRegion r);
void    nes_apu_set_rate(NESApu *a, int rate);
void    nes_apu_clock(NESApu *a);                                      /* one CPU cycle */
uint8_t nes_apu_read_status(NESApu *a, uint8_t open_bus);              /* $4015 */
uint8_t nes_apu_peek_status(const NESApu *a);
void    nes_apu_write(NESApu *a, uint16_t addr, uint8_t value);        /* $4000-$4013, $4015, $4017 */
/* The frame flag is visible in $4015 even while $4017 bit 6 inhibits the IRQ. */
static inline int nes_apu_irq(const NESApu *a)
{
    return (a->frame_irq && !(a->frame_mode & 0x40)) || a->dmc_irq;
}
/* DMC sample fetch: dma.c asks while dmc_request is set and delivers the byte. */
void    nes_apu_dmc_provide(NESApu *a, uint8_t value);
size_t  nes_apu_read(NESApu *a, float *out, size_t max);

/* ----------------------------------------------------------------- machine */
typedef struct NESDma {
    uint8_t  oam_pending, page;
    uint8_t  cpu_bus;           /* the 2A03's internal data bus: CPU accesses only */
    uint64_t pad_read[2];       /* cycle of the last read of $4016/$4017 */
    uint8_t  pad_bit[2];        /* ... and the bit it returned */
    uint64_t strobe_cycle;      /* when the strobe was last raised */
} NESDma;

struct NESMachine {
    M6502  cpu;
    NESPpu ppu;
    NESApu apu;
    NESDma dma;
    NESCart cart;
    uint8_t has_cart;

    NESRegion region, region_choice;         /* in use; as asked for */
    const NESTiming *timing;

    uint64_t cycles;            /* CPU cycles since power-on, DMA included */
    uint64_t master, ppu_master;
    uint64_t frames;
    uint8_t  ram[0x800];
    uint8_t  open_bus;
    uint8_t  strobe, pad[2], pad_shift[2];

    uint16_t fb[NES_SCREEN_W * NES_SCREEN_H];
};

/* One read or write cycle on the CPU bus: clocks, then the access. */
uint8_t nes_bus_read(NESMachine *m, uint16_t addr);
void    nes_bus_write(NESMachine *m, uint16_t addr, uint8_t value);
/* A DMA read; `halted` is the address the CPU is stopped on. */
uint8_t nes_bus_dma_read(NESMachine *m, uint16_t addr, uint16_t halted, int dmc);
/* A cycle without a bus access. */
void    nes_bus_idle(NESMachine *m);
/* Runs pending DMA before the CPU's read of `addr` (the CPU is halted). */
void    nes_dma_run(NESMachine *m, uint16_t addr);

#endif
