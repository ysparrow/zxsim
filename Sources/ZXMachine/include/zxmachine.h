/*
 * zxmachine.h - ZX Spectrum 48K machine. CONTRACT HEADER: the app uses it.
 *
 * Video: the ULA is emulated as a beam that advances with CPU T-states
 * (224 T/line, 312 lines, 69888 T/frame, 2 pixels per T-state). Every
 * border/attribute/pixel change lands where the beam is at that moment.
 * The framebuffer holds the visible raster (borders included) as palette
 * indices; the app's CRT shader turns indices into colours.
 *
 * Framebuffer geometry: ZX_SCREEN_W x ZX_SCREEN_H, with the 256x192 paper at
 * (ZX_BORDER_LEFT, ZX_BORDER_TOP).
 * Index: bits 0-2 = GRB colour (0 black,1 blue,2 red,3 magenta,4 green,
 * 5 cyan,6 yellow,7 white), bit 3 = BRIGHT. Indices 0..15.
 */
#ifndef ZXMACHINE_H
#define ZXMACHINE_H

#include <stddef.h>
#include <stdint.h>
#include "zxtape.h"
#include "zxbeta.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ZX_TSTATES_PER_LINE   224
#define ZX_LINES_PER_FRAME    312
#define ZX_TSTATES_PER_FRAME  69888
#define ZX_CPU_CLOCK          3500000
#define ZX_BORDER_LEFT        48
#define ZX_BORDER_TOP         48
#define ZX_SCREEN_W           352   /* 48 + 256 + 48 */
#define ZX_SCREEN_H           296   /* 48 + 192 + 56 */

typedef struct ZXMachine ZXMachine;

/* rom48 must point to 16384 bytes. */
ZXMachine *zx_machine_create(const uint8_t *rom48);
void       zx_machine_free(ZXMachine *m);
void       zx_machine_reset(ZXMachine *m);
int        zx_machine_load_trdos_rom(ZXMachine *m, const uint8_t *rom, size_t len);

/* Emulate exactly one frame (69888 T-states, plus any overshoot carried). */
void       zx_machine_run_frame(ZXMachine *m);
uint64_t   zx_machine_frame_count(const ZXMachine *m);

/* ZX_SCREEN_W * ZX_SCREEN_H palette indices, complete after run_frame. */
const uint8_t *zx_machine_framebuffer(const ZXMachine *m);

/* Keyboard matrix: row 0..7 = address line A8..A15 half-row, bit 0..4. */
void zx_machine_key(ZXMachine *m, int row, int bit, int pressed);
void zx_machine_release_all_keys(ZXMachine *m);
/* Kempston joystick port 0x1F: bits 0 R, 1 L, 2 D, 3 U, 4 fire. */
void zx_machine_kempston(ZXMachine *m, uint8_t state);

/* Audio: mono float samples in [-1,1], produced while frames run. */
void   zx_machine_set_audio_rate(ZXMachine *m, int sample_rate);
size_t zx_machine_audio_read(ZXMachine *m, float *out, size_t max);
void   zx_machine_set_tape_sound(ZXMachine *m, int on);

/* Media. Dispatch by extension (case-insensitive): tap/tzx/wav -> tape
 * (inserted, stopped), trd/scl -> Beta disk drive A (and, with auto-TR-DOS,
 * a reset into TR-DOS), sna/z80 -> snapshot (48K only), zip -> the best
 * supported file inside (tzx > tap > trd > scl > z80 > sna > wav).
 * Returns 1 on success; err may hold a warning even on success. */
int  zx_machine_load_file(ZXMachine *m, const uint8_t *data, size_t len,
                          const char *filename, char *err, size_t errlen);
ZXTape *zx_machine_tape(ZXMachine *m);   /* NULL if none */
ZXBeta *zx_machine_beta(ZXMachine *m);
void zx_machine_eject_tape(ZXMachine *m);
/* Instant ROM-trap loading for standard blocks (default on). */
void zx_machine_set_fast_load(ZXMachine *m, int on);
/* Start the tape automatically when the ROM LOAD routine runs (default on). */
void zx_machine_set_auto_tape(ZXMachine *m, int on);


/* ---- additions (the calls above keep their signatures) ------------------- */
struct Z80;

/* Reset with the TR-DOS ROM paged in (Beta 128 "magic" boot). Without a TR-DOS
 * ROM it is a plain reset. */
void zx_machine_reset_trdos(ZXMachine *m);
int  zx_machine_has_trdos(const ZXMachine *m);
int  zx_machine_trdos_paged(const ZXMachine *m);
/* Reset into TR-DOS automatically when a disk is inserted with
 * zx_machine_load_file (default on). */
void zx_machine_set_auto_trdos(ZXMachine *m, int on);
/* Auto-LOAD (default off): when zx_machine_load_file opens a tape, reset to
 * 48K BASIC and type LOAD "" (J, SYMBOL+P, SYMBOL+P, ENTER) once the ROM is
 * ready (about 1 s of emulated time). */
void zx_machine_set_auto_load(ZXMachine *m, int on);
/* Run the same reset + LOAD "" sequence now. */
void zx_machine_start_autoload(ZXMachine *m);
/* Kempston on port 0x1F (A5 low decode), default on. */
void zx_machine_set_kempston_enabled(ZXMachine *m, int on);
/* ULA "issue 3" (default) or issue 2 EAR behaviour. */
void zx_machine_set_issue3(ZXMachine *m, int on);

/* Save a .z80 v3 snapshot. Returns the size needed; writes only if cap is
 * large enough (call with out=NULL to query the size). */
size_t zx_machine_save_z80(ZXMachine *m, uint8_t *out, size_t cap);

/* Debug / test access. */
uint8_t zx_machine_peek(const ZXMachine *m, uint16_t addr);   /* as the CPU sees it */
void    zx_machine_poke(ZXMachine *m, uint16_t addr, uint8_t value);
struct Z80 *zx_machine_cpu(ZXMachine *m);
uint16_t zx_machine_pc(const ZXMachine *m);
uint32_t zx_machine_frame_tstate(const ZXMachine *m);   /* T-state inside the frame */
uint8_t zx_machine_border(const ZXMachine *m);

/* ---- save states (.zxstate) ---------------------------------------------
 * A complete, versioned, exact state of the machine: CPU, RAM, ULA latches,
 * border, audio synthesiser tail, TR-DOS paging, the Beta 128 interface with
 * all disks (modified sectors included), the tape (file bytes and exact
 * playback position) and the framebuffer. After loading, the machine runs
 * cycle-for-cycle identically to the one that was saved. Keyboard and
 * joystick input is not part of the state. Format: docs/EMULATION.md.
 * States are taken between frames. */
#define ZX_THUMB_PNG 1                 /* ZXStateMeta.thumb_format */

typedef struct ZXStateMeta {
    const char    *title;              /* program name (UTF-8), may be NULL */
    uint64_t       created;            /* Unix time in seconds, 0 = unknown */
    uint32_t       thumb_format;       /* 0 = no thumbnail, else ZX_THUMB_* */
    const uint8_t *thumb;              /* image bytes supplied by the app */
    size_t         thumb_len;
} ZXStateMeta;

/* Returns the size needed; writes only if cap is large enough (call with
 * out=NULL to query). meta may be NULL. Returns 0 on failure. */
size_t zx_machine_save_state(ZXMachine *m, const ZXStateMeta *meta, uint8_t *out, size_t cap);

/* Restores a state; the machine is unchanged if it fails. Emulation settings
 * (fast load, auto tape, issue 2/3, Kempston, ...) keep their current values
 * unless ZX_STATE_APPLY_SETTINGS is given, which restores the saved ones (what
 * a bug-report replay wants). err may hold a warning on success (for example
 * a different ROM). A state saved inside TR-DOS needs the TR-DOS ROM loaded. */
#define ZX_STATE_APPLY_SETTINGS 1u
int zx_machine_load_state(ZXMachine *m, const uint8_t *data, size_t len, char *err, size_t errlen);
int zx_machine_load_state_ex(ZXMachine *m, const uint8_t *data, size_t len, unsigned flags,
                             char *err, size_t errlen);

/* Reads only the descriptive part of a state file (cheap: no RAM unpacking,
 * no checksum). Pointers refer into `data`; title is not NUL-terminated. */
typedef struct ZXStateInfo {
    uint32_t       version;
    uint64_t       created;
    uint64_t       frames;             /* frames emulated when it was saved */
    uint32_t       tstate;
    uint16_t       pc;
    int            has_tape;
    int            trdos_paged;
    uint32_t       drive_mask;         /* bit n: drive n holds a disk */
    const char    *title;
    size_t         title_len;
    uint32_t       thumb_format;       /* 0 = none */
    const uint8_t *thumb;
    size_t         thumb_len;
} ZXStateInfo;
int zx_state_read_info(const uint8_t *data, size_t len, ZXStateInfo *info, char *err, size_t errlen);

/* ---- tape recording (SAVE) -------------------------------------------------
 * Everything the Spectrum saves goes to a "recorded tape" kept inside the
 * machine, a list of blocks that survives resets. Two sources feed it:
 *  - Fast save (default on): when the ROM SA-BYTES routine (0x04C2) is entered,
 *    the block (flag + data + checksum) is appended at once and the routine is
 *    completed with the state the ROM leaves. A BASIC SAVE therefore just works.
 *  - Edge recording: the MIC bit (bit 3) of port 0xFE writes is timestamped and
 *    cut into blocks after 300 ms of silence. A block with ROM timings becomes
 *    a standard data block (TAP-compatible); anything else is kept as exact
 *    pulses (TZX only). It is active while armed with zx_machine_tape_record(),
 *    and, with fast save off, automatically for each ROM SAVE.
 * Programs with their own savers never enter SA-BYTES, so the trap does not
 * touch them; arm edge recording to capture those. */
void zx_machine_set_fast_save(ZXMachine *m, int on);        /* default on */
/* With fast save off, record each ROM SAVE in real time without arming (default on). */
void zx_machine_set_auto_record(ZXMachine *m, int on);
/* Arm / disarm edge recording (disarming closes the open block). */
void zx_machine_tape_record(ZXMachine *m, int on);
/* 0 idle, 1 armed by zx_machine_tape_record, 2 recording a ROM SAVE automatically. */
int  zx_machine_tape_recording(const ZXMachine *m);
int  zx_machine_recorded_block_count(const ZXMachine *m);
const char *zx_machine_recorded_block_desc(const ZXMachine *m, int index);
/* Blocks recorded since the last export-and-mark; for "unsaved" warnings. */
int  zx_machine_recorded_unsaved(const ZXMachine *m);
void zx_machine_recorded_mark_saved(ZXMachine *m);
/* Serialises the recorded tape as ZX_TAPE_TAP or ZX_TAPE_TZX. Returns the size
 * (writes only if cap is large enough; out = NULL queries), 0 on error with a
 * message in err (e.g. non-standard blocks cannot go into a .tap). */
size_t zx_machine_export_recorded(ZXMachine *m, ZXTapeFormat fmt, uint8_t *out, size_t cap,
                                  char *err, size_t errlen);
void zx_machine_clear_recorded(ZXMachine *m);
/* Makes a copy of the recorded tape the current (stopped, rewound) tape, so it
 * can be LOADed at once. Does not reset the machine. Returns 1 on success. */
int  zx_machine_insert_recorded_tape(ZXMachine *m, char *err, size_t errlen);
/* Inserts tape data as the current tape without resetting the machine
 * (unlike zx_machine_load_file with auto-LOAD). fmt may be ZX_TAPE_AUTO. */
int  zx_machine_insert_tape(ZXMachine *m, const uint8_t *data, size_t len, ZXTapeFormat fmt,
                            char *err, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif
