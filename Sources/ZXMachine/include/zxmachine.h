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

/* Media. Dispatch by extension: tap/tzx/wav -> tape (inserted, stopped),
 * trd/scl -> Beta disk drive A, sna/z80 -> snapshot. Returns 1 on success. */
int  zx_machine_load_file(ZXMachine *m, const uint8_t *data, size_t len,
                          const char *filename, char *err, size_t errlen);
ZXTape *zx_machine_tape(ZXMachine *m);   /* NULL if none */
ZXBeta *zx_machine_beta(ZXMachine *m);
void zx_machine_eject_tape(ZXMachine *m);
/* Instant ROM-trap loading for standard blocks (default on). */
void zx_machine_set_fast_load(ZXMachine *m, int on);
/* Start the tape automatically when the ROM LOAD routine runs (default on). */
void zx_machine_set_auto_tape(ZXMachine *m, int on);

#ifdef __cplusplus
}
#endif
#endif
