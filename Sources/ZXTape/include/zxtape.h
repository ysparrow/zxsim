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

/* ---- Tape writer (recording) ------------------------------------------------
 * Builds a tape in memory, block by block, and serialises it as .tap or .tzx.
 * Internally the tape is a TZX 1.20 image; every call appends one LOGICAL block
 * (what the user would call "a block on the tape": a header, a data block, a
 * turbo block ...). Non-standard recordings may use several TZX blocks.
 *
 * Standard-speed data blocks are stored as TZX ID 0x10 (ID 0x11 with ROM
 * timings when longer than 65535 bytes) and can be exported as TAP. Anything
 * else is stored as pulse sequences (ID 0x12/0x13 + pause 0x20) or, if a pulse
 * does not fit 16 bits, as a direct recording (ID 0x15). */
typedef struct ZXTapeWriter ZXTapeWriter;

ZXTapeWriter *zx_tapew_create(void);
void          zx_tapew_free(ZXTapeWriter *w);
void          zx_tapew_clear(ZXTapeWriter *w);
int           zx_tapew_block_count(const ZXTapeWriter *w);
const char   *zx_tapew_block_desc(const ZXTapeWriter *w, int index);   /* e.g. "Standard: Program: test" */

/* Appends a standard-speed block: `data` = flag + payload + checksum, exactly
 * as the ROM saves it. `pause_ms` is the silence after the block. Returns 1 on
 * success, 0 if out of memory. */
int zx_tapew_append_data(ZXTapeWriter *w, const uint8_t *data, size_t len, uint32_t pause_ms);

/* Appends a raw recording given as the durations (T-states) of consecutive
 * pulses; the level toggles between pulses. Returns 1 on success. */
int zx_tapew_append_pulses(ZXTapeWriter *w, const uint32_t *pulses, size_t n, uint32_t pause_ms);

/* Appends a recording, detecting ROM-timing blocks: if the pulses are a
 * standard pilot + sync + bits sequence (any pilot length, timings within
 * about 30 % of the ROM's), the decoded bytes are stored as a standard data
 * block; otherwise as raw pulses. The last half-pulse of a recording has no
 * closing edge; a missing final half-bit is assumed equal to the previous half.
 * Returns 1 if stored as a standard block, 2 if stored as pulses, 0 on error. */
int zx_tapew_append_recording(ZXTapeWriter *w, const uint32_t *pulses, size_t n, uint32_t pause_ms);

/* Changes the pause after the last block (ms; 0 is treated as 1 for pulse blocks). */
int zx_tapew_set_last_pause(ZXTapeWriter *w, uint32_t pause_ms);

/* 1 if every block is standard-speed and can be written as .tap. */
int zx_tapew_is_tap_compatible(const ZXTapeWriter *w);

/* Serialises the tape as ZX_TAPE_TAP or ZX_TAPE_TZX. Returns the size; the
 * bytes are written only if `cap` is large enough (call with out = NULL to
 * query the size). Returns 0 and fills `err` if the tape cannot be written in
 * that format (non-standard blocks cannot go into a .tap) or is empty. The
 * .tzx output starts with the 10-byte header; blocks can be appended to an
 * existing .tzx file by dropping those first 10 bytes. */
size_t zx_tapew_serialize(const ZXTapeWriter *w, ZXTapeFormat fmt, uint8_t *out, size_t cap,
                          char *err, size_t errlen);

/* A playable copy of the tape (rewound, stopped). NULL if empty. */
ZXTape *zx_tapew_to_tape(const ZXTapeWriter *w, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif
