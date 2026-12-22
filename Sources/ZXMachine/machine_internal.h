/* machine_internal.h - private state of the 48K machine (not part of the contract). */
#ifndef MACHINE_INTERNAL_H
#define MACHINE_INTERNAL_H

#include "zxmachine.h"
#include "z80.h"
#include "zxarchive.h"
#include "tape_rec.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

/* ---- timing constants (all in T-states of the frame, "callback timeline":
 * the value cpu->tstates has inside a bus callback, see z80.h) ------------ */

/* Contention starts with a cycle that begins at T=14335 (Fuse convention);
 * pattern 6,5,4,3,2,1,0,0 for 128 T of each of the 192 paper lines. */
#define ZX_CONTENTION_START   14335
/* ULA fetch / display timing (callback timeline).
 * ZX_FETCH_FIRST: T of the first screen fetch of a line (bitmap byte of block
 * 0; then attr, bitmap+1, attr+1 on the next three T-states, then 4 idle T).
 * Calibrated with the 48K timing test suite (floating bus groups): a port read
 * that samples the data bus on T gets the byte fetched on T, where the sampling
 * T-state is the last T of the I/O cycle (see io_sample_time in machine.c).
 * ZX_FETCH_LEAD: the shift register is loaded this many T after the first
 * fetch, so the first pixel of the paper is shown at ZX_DISPLAY_T0 (a multiple
 * of 4, the pixel block grid). */
#define ZX_FETCH_FIRST        14338
#define ZX_FETCH_LEAD         2
#define ZX_DISPLAY_T0         (ZX_FETCH_FIRST + ZX_FETCH_LEAD)     /* 14340 */
/* An OUT 0xFE completes this many T after the out-callback time; the border
 * is re-latched by the ULA every 4 T (8 pixels), a new colour shows from the
 * first 4-T block that starts at or after that moment. */
#define ZX_BORDER_DELAY       3
#define ZX_INT_LENGTH         32
#define ZX_TICKS_PER_FRAME    (ZX_TSTATES_PER_FRAME / 4)
/* First 4-T block of the framebuffer: left border of raster row 0. */
#define ZX_FB_TICK0           ((ZX_DISPLAY_T0 - 24 - 48 * ZX_TSTATES_PER_LINE) / 4)
#define ZX_FB_TICKS_PER_ROW   (ZX_TSTATES_PER_LINE / 4)            /* 56 */

#define ZX_AUDIO_TAPS         24
#define ZX_AUDIO_PHASES       256
#define ZX_AUDIO_RING         65536     /* delta accumulator (samples) */
#define ZX_AUDIO_OUT_CAP      65536     /* output FIFO (samples)       */

struct ZXMachine {
    Z80      cpu;
    uint8_t  rom48[16384];
    uint8_t  trdos_rom[16384];
    int      have_trdos;
    int      trdos_paged;
    int      auto_trdos;
    uint8_t  ram[49152];

    /* time */
    uint64_t frame_base;         /* absolute T-state of the start of the current frame */
    uint64_t frames;
    uint8_t  contention[ZX_CONTENTION_START + 192 * 224];   /* extra wait states by cycle start T */

    /* input */
    uint8_t  keys[8];
    uint8_t  script_keys[8];     /* keys pressed by the auto-LOAD script (ORed with keys) */
    int      auto_load;          /* reset + type LOAD "" when a tape is opened */
    int      autotype_step;      /* -1 idle; otherwise index into the chord list */
    uint64_t autotype_since;     /* frame count at reset / at the last key change */
    int      autotype_down;      /* current chord is held */
    uint8_t  kempston;
    int      kempston_enabled;
    int      issue3;

    /* ULA */
    uint8_t  border;             /* 0..7 */
    uint8_t  last_fe;
    int      flash_count;        /* frames since last flash toggle */
    int      flash_phase;
    uint32_t fetch_group;        /* next fetch group 0..3071 */
    uint32_t fetch_sub;          /* next event inside the group 0..3 */
    uint32_t render_tick;        /* next tick (4 T) to render */
    uint8_t  lat_bm[192 * 32];
    uint8_t  lat_at[192 * 32];
    uint8_t  fb[ZX_SCREEN_W * ZX_SCREEN_H];

    /* tape */
    ZXTape  *tape;
    uint64_t tape_last;
    int      tape_sound;
    int      fast_load;
    int      auto_tape;
    int      auto_started;
    uint32_t fe_reads;           /* port 0xFE reads in the current frame */
    uint64_t last_poll_frame;

    /* tape recording (tape_rec.c) */
    ZXRec    rec;

    /* Beta */
    ZXBeta  *beta;

    /* audio */
    int      audio_rate;
    float    kernel[ZX_AUDIO_PHASES][ZX_AUDIO_TAPS];
    double  *acc;                /* ZX_AUDIO_RING deltas */
    int64_t  next_sample;        /* next output sample number to emit */
    double   integ;
    double   hp_prev_in, hp_prev_out;
    float    cur_level;
    float   *out;                /* FIFO ring */
    size_t   out_head, out_count;
};

/* video.c */
void     zx_video_init(ZXMachine *m);
void     zx_video_seek(ZXMachine *m, uint32_t tstate);
void     zx_video_fetch_to(ZXMachine *m, uint32_t tstate);
void     zx_video_border_event(ZXMachine *m, uint32_t tstate);
void     zx_video_end_frame(ZXMachine *m);
uint8_t  zx_video_floating_bus(const ZXMachine *m, uint32_t tstate);

/* audio.c */
void     zx_audio_init(ZXMachine *m);
void     zx_audio_free(ZXMachine *m);
void     zx_audio_reset(ZXMachine *m, uint64_t abs_t);
void     zx_audio_set_rate(ZXMachine *m, int rate, uint64_t abs_t);
void     zx_audio_level(ZXMachine *m, uint64_t abs_t, float level);
void     zx_audio_end_frame(ZXMachine *m, uint64_t abs_t_end);

/* machine.c */
uint64_t zx_machine_abs(const ZXMachine *m);
void     zx_machine_update_audio_level(ZXMachine *m, uint64_t abs_t);
float    zx_machine_compute_level(const ZXMachine *m);
void     zx_machine_write(ZXMachine *m, uint16_t addr, uint8_t v);
void     zx_machine_tape_sync(ZXMachine *m, uint64_t abs_t);
void     zx_machine_reset_internal(ZXMachine *m, int trdos);
int      zx_machine_tape_trap(ZXMachine *m);

/* snapshot.c */
int      zx_snapshot_load_sna(ZXMachine *m, const uint8_t *d, size_t n, char *err, size_t el);
int      zx_snapshot_load_z80(ZXMachine *m, const uint8_t *d, size_t n, char *err, size_t el);
void     zxm_set_err(char *err, size_t el, const char *msg);

/* media.c: extracts the best supported entry. Returns malloc'd data or NULL. */
uint8_t *zx_zip_extract_best(const uint8_t *zip, size_t zlen, char *name_out, size_t name_cap,
                             char *err, size_t el, size_t *out_len);

#endif
