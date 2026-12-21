/* zxtape_internal.h - private structures shared by the ZXTape sources. */
#ifndef ZXTAPE_INTERNAL_H
#define ZXTAPE_INTERNAL_H

#include "zxtape.h"
#include "zxinflate.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/* Block ids: TZX ids are 0x00..0xFF; synthetic ids above. */
enum { ID_TAP = 0x100, ID_BAD = 0x1FF, ID_WAV = 0x200 };

typedef struct {
    uint32_t off;     /* offset of the block body in the data copy      */
    uint32_t len;     /* body length (TAP: data length incl. flag+chk)  */
    uint16_t id;
    char     desc[96];
} ZXBlock;

/* What the player is doing inside the current block. */
enum { K_NONE = 0, K_DATA, K_TONE, K_PULSES, K_DIRECT, K_CSW, K_GEN, K_PAUSE, K_WAV };

typedef struct {
    /* K_DATA */
    uint32_t pilot, s1, s2, b0, b1, pilot_n;
    const uint8_t *p;
    uint32_t len;
    uint32_t used;
    int      phase, bit, half;
    uint32_t cnt, pos;
    /* K_TONE / K_PULSES / K_DIRECT / K_CSW */
    uint32_t tone_len, idx, ts, rate;
    uint32_t total_bits;
    /* pause (shared) */
    uint32_t pause_ms, pause_rest;
    int      ps;
    /* K_GEN (block 0x19) */
    const uint8_t *pdefs, *pstream, *ddefs, *dstream;
    uint32_t totp, totd, entry, rep_left, didx, bitpos;
    int      npp, npd, asp, asd, nb, gphase, in_sym, pidx, maxp;
    const uint8_t *sym;
} ZXGen;

typedef struct {
    size_t   data_off, frames, frame;
    uint32_t rate;
    int      channels, bits, is_float, bpf;
    double   t_per_frame;       /* T-states per sample frame */
    /* decoder state */
    float    mean, peak, yprev;
    float    alpha, decay;
    int      sch;
    int64_t  last_edge;
    int      tail_done;
    float    hyst;
} ZXWav;

#define LOOP_MAX 32
#define CALL_MAX 32

struct ZXTape {
    ZXTapeFormat fmt;
    uint8_t *data;
    size_t   len;
    ZXBlock *blocks;
    int      nblocks, cap;

    int      playing, ear;
    int      cur, kind, need_edge;
    uint64_t remain;                 /* T-states left in the current pulse */

    struct { int start, count; }  loops[LOOP_MAX];
    int nloops;
    struct { int call, next, n; } calls[CALL_MAX];
    int ncalls;

    ZXGen g;
    ZXWav w;
    uint8_t *csw_buf;                /* decompressed CSW data (Z-RLE) */
};

static inline uint32_t rd16(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }
static inline uint32_t rd24(const uint8_t *p) { return rd16(p) | ((uint32_t)p[2] << 16); }
static inline uint32_t rd32(const uint8_t *p) { return rd24(p) | ((uint32_t)p[3] << 24); }

/* tzx.c */
int  zx_parse_tap(ZXTape *t, char *err, size_t errlen);
int  zx_parse_tzx(ZXTape *t, char *err, size_t errlen);
ZXBlock *zx_add_block(ZXTape *t, uint16_t id, uint32_t off, uint32_t len);
void describe_tzx(ZXTape *t, ZXBlock *b);   /* fills b->desc (used by the tape writer too) */
void zx_set_err(char *err, size_t errlen, const char *msg);

/* wav.c */
int  zx_parse_wav(ZXTape *t, char *err, size_t errlen);
void zx_wav_reset(ZXTape *t);
int  zx_wav_step(ZXTape *t);   /* 1: pulse emitted, 0: stream finished */

/* csw.c */

#endif
