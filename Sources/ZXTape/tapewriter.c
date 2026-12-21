/*
 * tapewriter.c - builds a tape in memory (see zxtape.h, "Tape writer").
 *
 * The tape is kept as a TZX 1.20 image inside a ZXTape, so block descriptions
 * and playback reuse the parser. A table of logical blocks maps what the user
 * sees as one block onto one or more TZX blocks.
 */
#include "zxtape_internal.h"

#define DIRECT_TS 40            /* T-states per sample of a direct recording */
#define STD_PILOT_MIN 256       /* shortest pilot accepted as a standard block */

typedef struct {
    int first, count;           /* TZX block range */
    char desc[96];
} WBlock;

struct ZXTapeWriter {
    ZXTape  *t;                 /* TZX image: 10-byte header + blocks */
    size_t   cap;
    WBlock  *lb;
    int      nlb, lcap;
};

static const uint8_t tzx_header[10] = { 'Z', 'X', 'T', 'a', 'p', 'e', '!', 0x1A, 1, 20 };

static int reset_image(ZXTapeWriter *w)
{
    ZXTape *t = w->t;
    free(t->blocks);
    t->blocks = NULL; t->nblocks = 0; t->cap = 0;
    t->len = sizeof tzx_header;
    memcpy(t->data, tzx_header, sizeof tzx_header);
    w->nlb = 0;
    return 1;
}

ZXTapeWriter *zx_tapew_create(void)
{
    ZXTapeWriter *w = (ZXTapeWriter *)calloc(1, sizeof *w);
    if (!w) return NULL;
    w->t = (ZXTape *)calloc(1, sizeof *w->t);
    if (!w->t) { free(w); return NULL; }
    w->cap = 4096;
    w->t->data = (uint8_t *)malloc(w->cap);
    if (!w->t->data) { free(w->t); free(w); return NULL; }
    w->t->fmt = ZX_TAPE_TZX;
    reset_image(w);
    return w;
}

void zx_tapew_free(ZXTapeWriter *w)
{
    if (!w) return;
    free(w->lb);
    zx_tape_free(w->t);
    free(w);
}

void zx_tapew_clear(ZXTapeWriter *w) { if (w) reset_image(w); }
int  zx_tapew_block_count(const ZXTapeWriter *w) { return w ? w->nlb : 0; }
const char *zx_tapew_block_desc(const ZXTapeWriter *w, int i)
{
    return (w && i >= 0 && i < w->nlb) ? w->lb[i].desc : "";
}

/* ---- block plumbing ------------------------------------------------------ */

/* Appends one TZX block (id + body) to the image. */
static int put_block(ZXTapeWriter *w, uint8_t id, const uint8_t *body, size_t n)
{
    ZXTape *t = w->t;
    size_t need = t->len + 1 + n;
    if (need > w->cap) {
        size_t nc = w->cap;
        while (nc < need) nc *= 2;
        uint8_t *nd = (uint8_t *)realloc(t->data, nc);
        if (!nd) return 0;
        t->data = nd; w->cap = nc;
    }
    t->data[t->len] = id;
    if (n) memcpy(t->data + t->len + 1, body, n);
    ZXBlock *b = zx_add_block(t, id, (uint32_t)(t->len + 1), (uint32_t)n);
    if (!b) return 0;
    t->len = need;
    describe_tzx(t, b);
    return 1;
}

static int lb_begin(ZXTapeWriter *w)   /* returns the TZX index where the logical block starts */
{
    return w->t->nblocks;
}

static int lb_end(ZXTapeWriter *w, int first, const char *desc)
{
    if (w->nlb == w->lcap) {
        int nc = w->lcap ? w->lcap * 2 : 16;
        WBlock *nb = (WBlock *)realloc(w->lb, (size_t)nc * sizeof *nb);
        if (!nb) return 0;
        w->lb = nb; w->lcap = nc;
    }
    WBlock *b = &w->lb[w->nlb++];
    b->first = first;
    b->count = w->t->nblocks - first;
    snprintf(b->desc, sizeof b->desc, "%s", desc);
    return 1;
}

static void wr16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr24(uint8_t *p, uint32_t v) { wr16(p, v); p[2] = (uint8_t)(v >> 16); }

/* ---- standard data -------------------------------------------------------- */

int zx_tapew_append_data(ZXTapeWriter *w, const uint8_t *data, size_t len, uint32_t pause_ms)
{
    if (!w || (!data && len) || len > 0xFFFFFFu) return 0;
    if (pause_ms > 0xFFFF) pause_ms = 0xFFFF;
    int first = lb_begin(w);
    uint8_t *body;
    int ok;
    if (len <= 0xFFFF) {
        body = (uint8_t *)malloc(4 + len);
        if (!body) return 0;
        wr16(body, pause_ms); wr16(body + 2, (uint32_t)len);
        if (len) memcpy(body + 4, data, len);
        ok = put_block(w, 0x10, body, 4 + len);
    } else {                                    /* too long for ID 0x10: turbo block with ROM timings */
        body = (uint8_t *)malloc(18 + len);
        if (!body) return 0;
        wr16(body, 2168); wr16(body + 2, 667); wr16(body + 4, 735); wr16(body + 6, 855); wr16(body + 8, 1710);
        wr16(body + 10, len && data[0] >= 128 ? 3223 : 8063);
        body[12] = 8; wr16(body + 13, pause_ms); wr24(body + 15, (uint32_t)len);
        memcpy(body + 18, data, len);
        ok = put_block(w, 0x11, body, 18 + len);
    }
    free(body);
    if (!ok) return 0;
    const ZXBlock *b = &w->t->blocks[first];
    return lb_end(w, first, b->desc);
}

/* ---- raw pulses ------------------------------------------------------------ */

static int append_direct(ZXTapeWriter *w, const uint32_t *d, size_t n, uint32_t pause_ms, const char *label)
{
    uint64_t total = 0;
    for (size_t i = 0; i < n; i++) total += d[i];
    uint64_t nbits = (total + DIRECT_TS - 1) / DIRECT_TS;
    if (nbits == 0) nbits = 1;
    size_t nbytes = (size_t)((nbits + 7) / 8);
    if (nbytes > 0xFFFFFFu) return 0;
    uint8_t *body = (uint8_t *)calloc(1, 8 + nbytes);
    if (!body) return 0;
    wr16(body, DIRECT_TS); wr16(body + 2, pause_ms);
    body[4] = (uint8_t)((nbits & 7) ? (nbits & 7) : 8);
    wr24(body + 5, (uint32_t)nbytes);
    /* level starts high (the first pulse toggles from 0) and flips per pulse;
     * sample boundaries come from the cumulative time, so there is no drift */
    uint64_t t0 = 0, pos = 0;
    int level = 1;
    for (size_t i = 0; i < n; i++, level ^= 1) {
        t0 += d[i];
        uint64_t end = (t0 + DIRECT_TS / 2) / DIRECT_TS;
        if (end > nbits) end = nbits;
        if (level)
            for (; pos < end; pos++) body[8 + (pos >> 3)] |= (uint8_t)(0x80 >> (pos & 7));
        else pos = end > pos ? end : pos;
    }
    int first = lb_begin(w);
    int ok = put_block(w, 0x15, body, 8 + nbytes);
    free(body);
    if (!ok) return 0;
    char desc[96];
    snprintf(desc, sizeof desc, "%s: %zu pulses, %.2f s", label, n, (double)total / ZX_TAPE_CLOCK);
    return lb_end(w, first, desc);
}

int zx_tapew_append_pulses(ZXTapeWriter *w, const uint32_t *d, size_t n, uint32_t pause_ms)
{
    if (!w || (!d && n)) return 0;
    if (pause_ms > 0xFFFF) pause_ms = 0xFFFF;
    uint64_t total = 0;
    int direct = 0;
    for (size_t i = 0; i < n; i++) { total += d[i]; if (d[i] == 0 || d[i] > 0xFFFF) direct = 1; }
    if (direct) return append_direct(w, d, n, pause_ms, "Non-standard (direct recording)");

    int first = lb_begin(w);
    uint8_t seq[1 + 255 * 2];
    int nseq = 0;
    size_t i = 0;
    #define FLUSH_SEQ() do { if (nseq) { seq[0] = (uint8_t)nseq; if (!put_block(w, 0x13, seq, 1 + 2 * (size_t)nseq)) return 0; nseq = 0; } } while (0)
    while (i < n) {
        size_t r = 1;
        while (i + r < n && d[i + r] == d[i] && r < 0xFFFF) r++;
        if (r >= 8) {
            FLUSH_SEQ();
            uint8_t tone[4];
            wr16(tone, d[i]); wr16(tone + 2, (uint32_t)r);
            if (!put_block(w, 0x12, tone, 4)) return 0;
            i += r;
        } else {
            seq[1 + 2 * nseq] = (uint8_t)d[i]; seq[2 + 2 * nseq] = (uint8_t)(d[i] >> 8);
            nseq++; i++;
            if (nseq == 255) FLUSH_SEQ();
        }
    }
    FLUSH_SEQ();
    #undef FLUSH_SEQ
    if (pause_ms) {
        uint8_t p[2];
        wr16(p, pause_ms);
        if (!put_block(w, 0x20, p, 2)) return 0;
    }
    if (w->t->nblocks == first) {                  /* nothing at all: keep the logical block non-empty */
        uint8_t p[2] = { 1, 0 };
        if (!put_block(w, 0x20, p, 2)) return 0;
    }
    char desc[96];
    snprintf(desc, sizeof desc, "Non-standard: %zu pulses, %.2f s", n, (double)total / ZX_TAPE_CLOCK);
    return lb_end(w, first, desc);
}

/* ---- standard-block detection ---------------------------------------------- */

static int near_to(uint32_t v, uint32_t nominal, uint32_t pct)
{
    uint64_t x = (uint64_t)v * 100;
    return x >= (uint64_t)nominal * (100 - pct) && x <= (uint64_t)nominal * (100 + pct);
}

/* Returns a malloc'd byte array (flag + data + checksum) or NULL. */
static uint8_t *detect_standard(const uint32_t *d, size_t n, size_t *out_len)
{
    size_t i = 0;
    while (i < n && near_to(d[i], 2168, 12)) i++;
    if (i < STD_PILOT_MIN || i + 2 > n) return NULL;
    if (!near_to(d[i], 667, 30) || !near_to(d[i + 1], 735, 30)) return NULL;
    i += 2;
    size_t rest = n - i, nbits;
    /* Two pulses per bit. An odd count is either a recording whose last half-pulse
     * has no closing edge (one pulse short: the last half is assumed equal to the
     * first), or one extra pulse after the data, the level change that follows
     * the block (the ROM's epilogue writes the border to port 0xFE). Byte
     * alignment tells which. */
    if (rest % 2 == 0) nbits = rest / 2;
    else if (((rest - 1) / 2) % 8 == 0) nbits = (rest - 1) / 2;
    else nbits = (rest + 1) / 2;
    if (nbits < 16 || nbits % 8) return NULL;
    size_t nbytes = nbits / 8;
    uint8_t *buf = (uint8_t *)calloc(1, nbytes);
    if (!buf) return NULL;
    for (size_t b = 0; b < nbits; b++, i += 2) {
        uint32_t a = d[i];
        int bit;
        if (near_to(a, 855, 30)) bit = 0;
        else if (near_to(a, 1710, 30)) bit = 1;
        else { free(buf); return NULL; }
        if (i + 1 < n) {
            uint32_t c = d[i + 1];
            if (!near_to(c, bit ? 1710 : 855, 30)) { free(buf); return NULL; }
        }
        if (bit) buf[b >> 3] |= (uint8_t)(0x80 >> (b & 7));
    }
    *out_len = nbytes;
    return buf;
}

int zx_tapew_append_recording(ZXTapeWriter *w, const uint32_t *d, size_t n, uint32_t pause_ms)
{
    if (!w || (!d && n)) return 0;
    size_t len = 0;
    uint8_t *bytes = detect_standard(d, n, &len);
    if (bytes) {
        int ok = zx_tapew_append_data(w, bytes, len, pause_ms);
        free(bytes);
        return ok ? 1 : 0;
    }
    return zx_tapew_append_pulses(w, d, n, pause_ms) ? 2 : 0;
}

int zx_tapew_set_last_pause(ZXTapeWriter *w, uint32_t ms)
{
    if (!w || w->nlb == 0) return 0;
    if (ms > 0xFFFF) ms = 0xFFFF;
    ZXTape *t = w->t;
    ZXBlock *b = &t->blocks[t->nblocks - 1];
    uint8_t *p = t->data + b->off;
    switch (b->id) {
    case 0x10: wr16(p, ms); return 1;
    case 0x11: wr16(p + 13, ms); return 1;
    case 0x15: wr16(p + 2, ms); return 1;
    case 0x20: wr16(p, ms ? ms : 1); return 1;
    default: return 0;
    }
}

/* ---- output ---------------------------------------------------------------- */

int zx_tapew_is_tap_compatible(const ZXTapeWriter *w)
{
    if (!w) return 0;
    for (int i = 0; i < w->nlb; i++)
        if (w->lb[i].count != 1 || w->t->blocks[w->lb[i].first].id != 0x10) return 0;
    return 1;
}

size_t zx_tapew_serialize(const ZXTapeWriter *w, ZXTapeFormat fmt, uint8_t *out, size_t cap,
                          char *err, size_t errlen)
{
    if (err && errlen) err[0] = 0;
    if (!w || w->nlb == 0) { zx_set_err(err, errlen, "There is nothing recorded"); return 0; }
    const ZXTape *t = w->t;
    if (fmt == ZX_TAPE_TZX) {
        if (out && cap >= t->len) memcpy(out, t->data, t->len);
        return t->len;
    }
    if (fmt != ZX_TAPE_TAP) { zx_set_err(err, errlen, "Unsupported output format"); return 0; }
    size_t total = 0;
    for (int i = 0; i < w->nlb; i++) {
        const ZXBlock *b = &t->blocks[w->lb[i].first];
        if (w->lb[i].count != 1 || b->id != 0x10) {
            char msg[160];
            snprintf(msg, sizeof msg, "Block %d (%s) is not a standard-speed block, so it cannot be saved as .tap. Save as .tzx instead.",
                     i + 1, w->lb[i].desc);
            zx_set_err(err, errlen, msg);
            return 0;
        }
        total += 2 + rd16(t->data + b->off + 2);
    }
    if (out && cap >= total) {
        size_t pos = 0;
        for (int i = 0; i < w->nlb; i++) {
            const uint8_t *p = t->data + t->blocks[w->lb[i].first].off;
            uint32_t l = rd16(p + 2);
            wr16(out + pos, l);
            memcpy(out + pos + 2, p + 4, l);
            pos += 2 + l;
        }
    }
    return total;
}

ZXTape *zx_tapew_to_tape(const ZXTapeWriter *w, char *err, size_t errlen)
{
    if (!w || w->nlb == 0) { zx_set_err(err, errlen, "There is nothing recorded"); return NULL; }
    return zx_tape_open(w->t->data, w->t->len, ZX_TAPE_TZX, err, errlen);
}
