/*
 * zxtape.h - tape playback (TAP, TZX, WAV) as an EAR-level stream.
 * CONTRACT HEADER: the machine depends on it.
 * All times are in Spectrum 48K T-states (3 500 000 Hz).
 */
#ifndef ZXTAPE_H
#define ZXTAPE_H

#include <stddef.h>
#include <stdint.h>
#include "zxinflate.h"   /* also used by the machine's ZIP reader */

#ifdef __cplusplus
extern "C" {
#endif

#define ZX_TAPE_CLOCK 3500000

typedef enum { ZX_TAPE_AUTO = 0, ZX_TAPE_TAP, ZX_TAPE_TZX, ZX_TAPE_WAV } ZXTapeFormat;

typedef struct ZXTape ZXTape;

/* Parses a copy of `data`. Returns NULL and fills err on failure.
 * AUTO detects by content ("ZXTape!" header, "RIFF....WAVE", else TAP). */
ZXTape *zx_tape_open(const uint8_t *data, size_t len, ZXTapeFormat fmt,
                     char *err, size_t errlen);
void    zx_tape_free(ZXTape *t);
ZXTapeFormat zx_tape_format(const ZXTape *t);

void zx_tape_play(ZXTape *t);
void zx_tape_stop(ZXTape *t);
int  zx_tape_is_playing(const ZXTape *t);
void zx_tape_rewind(ZXTape *t);
int  zx_tape_at_end(const ZXTape *t);

/* Advance playback by `tstates`. Returns the EAR level (0/1) at the new
 * position. When stopped, time does not advance and the level holds.
 * Handles TZX pauses, loops, "stop tape" / "stop if 48K" (stops playback). */
int  zx_tape_advance(ZXTape *t, uint32_t tstates);
int  zx_tape_ear(const ZXTape *t);

/* Block list for the UI. For WAV there is one block. */
int         zx_tape_block_count(const ZXTape *t);
const char *zx_tape_block_desc(const ZXTape *t, int index); /* e.g. "Program: ELITE" */
int         zx_tape_current_block(const ZXTape *t);
void        zx_tape_seek_block(ZXTape *t, int index);

/* Instant (ROM-trap) loading: if the block at the current position is a
 * standard-ROM-timing data block (TAP block, TZX ID 10, or ID 11 with ROM
 * timings), return its bytes (flag + data + checksum) and move past it.
 * Returns 1 on success, 0 if not possible (WAV, turbo block, end of tape). */
int zx_tape_take_data_block(ZXTape *t, const uint8_t **data, size_t *len);

/* Additions (not in the original contract) ---------------------------------
 * Advances until the EAR level changes, at most `max_tstates`. Returns 1 if
 * the level changed (*elapsed = T-states consumed; advance(elapsed) from the
 * same state returns the new level), 0 if not (or the tape stopped/ended).
 * Useful for tests, tools and for machines that want to skip idle time. */
int zx_tape_next_edge(ZXTape *t, uint32_t max_tstates, uint32_t *elapsed);

/* WAV decoding tuning: Schmitt-trigger hysteresis 0..1 (default 0.1). */
void zx_tape_set_wav_hysteresis(ZXTape *t, float h);

/* State serialisation (for save states). The blob holds the original file
 * bytes and the exact playback position (block, pulse, WAV decoder). Returns
 * the size needed; writes only if cap is large enough (out may be NULL to
 * query); returns 0 on failure. */
size_t  zx_tape_save_state(const ZXTape *t, uint8_t *out, size_t cap);
/* Re-creates a tape from a blob made by zx_tape_save_state, positioned exactly
 * where it was saved (playing or stopped). NULL on error (err filled). */
ZXTape *zx_tape_load_state(const uint8_t *data, size_t len, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif
