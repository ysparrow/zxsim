/*
 * state.c - tape state serialisation (save/restore the tape and its position).
 *
 * Blob layout (little endian):
 *   "ZXTS" u8 version(1)
 *   u8 format, u32 len, original file bytes
 *   playback: playing, ear, cur, kind, need_edge (i32), remain (u64),
 *             loops, calls, the block generator (pointers stored as offsets
 *             into the file copy, or into the inflated CSW buffer) and the
 *             WAV decoder state.
 * The tape is re-opened from the file bytes, so all derived tables (block
 * list, WAV geometry) are rebuilt; only the playback position is overlaid.
 */
#include "zxtape_internal.h"
#include "zxser.h"

#define TS_VERSION 1
#define PTR_NULL   0xFFFFFFFFu
#define PTR_CSW    0x80000000u

static uint32_t ptr_enc(const ZXTape *t, const uint8_t *p)
{
    if (!p) return PTR_NULL;
    if (p >= t->data && p <= t->data + t->len) return (uint32_t)(p - t->data);
    if (t->csw_buf && p >= t->csw_buf) return PTR_CSW | (uint32_t)(p - t->csw_buf);
    return PTR_NULL;
}

static const uint8_t *ptr_dec(const ZXTape *t, uint32_t v, size_t csw_len, int *bad)
{
    if (v == PTR_NULL) return NULL;
    if (v & PTR_CSW) {
        uint32_t off = v & ~PTR_CSW;
        if (!t->csw_buf || off > csw_len) { *bad = 1; return NULL; }
        return t->csw_buf + off;
    }
    if (v > t->len) { *bad = 1; return NULL; }
    return t->data + v;
}

size_t zx_tape_save_state(const ZXTape *t, uint8_t *out, size_t cap)
{
    if (!t) return 0;
    ZXW w; zxw_init(&w);
    zxw_bytes(&w, "ZXTS", 4);
    zxw_u8(&w, TS_VERSION);
    zxw_u8(&w, (uint32_t)t->fmt);
    zxw_u32(&w, (uint32_t)t->len);
    zxw_bytes(&w, t->data, t->len);

    zxw_u32(&w, (uint32_t)t->playing); zxw_u32(&w, (uint32_t)t->ear);
    zxw_u32(&w, (uint32_t)t->cur); zxw_u32(&w, (uint32_t)t->kind);
    zxw_u32(&w, (uint32_t)t->need_edge);
    zxw_u64(&w, t->remain);
    zxw_u32(&w, (uint32_t)t->nloops);
    for (int i = 0; i < LOOP_MAX; i++) { zxw_u32(&w, (uint32_t)t->loops[i].start); zxw_u32(&w, (uint32_t)t->loops[i].count); }
    zxw_u32(&w, (uint32_t)t->ncalls);
    for (int i = 0; i < CALL_MAX; i++) {
        zxw_u32(&w, (uint32_t)t->calls[i].call); zxw_u32(&w, (uint32_t)t->calls[i].next); zxw_u32(&w, (uint32_t)t->calls[i].n);
    }
    zxw_u32(&w, t->csw_buf ? 1 : 0);

    const ZXGen *g = &t->g;
    zxw_u32(&w, g->pilot); zxw_u32(&w, g->s1); zxw_u32(&w, g->s2); zxw_u32(&w, g->b0);
    zxw_u32(&w, g->b1); zxw_u32(&w, g->pilot_n);
    zxw_u32(&w, ptr_enc(t, g->p));
    zxw_u32(&w, g->len); zxw_u32(&w, g->used);
    zxw_u32(&w, (uint32_t)g->phase); zxw_u32(&w, (uint32_t)g->bit); zxw_u32(&w, (uint32_t)g->half);
    zxw_u32(&w, g->cnt); zxw_u32(&w, g->pos);
    zxw_u32(&w, g->tone_len); zxw_u32(&w, g->idx); zxw_u32(&w, g->ts); zxw_u32(&w, g->rate);
    zxw_u32(&w, g->total_bits);
    zxw_u32(&w, g->pause_ms); zxw_u32(&w, g->pause_rest); zxw_u32(&w, (uint32_t)g->ps);
    zxw_u32(&w, ptr_enc(t, g->pdefs)); zxw_u32(&w, ptr_enc(t, g->pstream));
    zxw_u32(&w, ptr_enc(t, g->ddefs)); zxw_u32(&w, ptr_enc(t, g->dstream));
    zxw_u32(&w, g->totp); zxw_u32(&w, g->totd); zxw_u32(&w, g->entry); zxw_u32(&w, g->rep_left);
    zxw_u32(&w, g->didx); zxw_u32(&w, g->bitpos);
    zxw_u32(&w, (uint32_t)g->npp); zxw_u32(&w, (uint32_t)g->npd); zxw_u32(&w, (uint32_t)g->asp);
    zxw_u32(&w, (uint32_t)g->asd); zxw_u32(&w, (uint32_t)g->nb); zxw_u32(&w, (uint32_t)g->gphase);
    zxw_u32(&w, (uint32_t)g->in_sym); zxw_u32(&w, (uint32_t)g->pidx); zxw_u32(&w, (uint32_t)g->maxp);
    zxw_u32(&w, ptr_enc(t, g->sym));

    const ZXWav *v = &t->w;
    zxw_u64(&w, v->frame);
    zxw_f32(&w, v->mean); zxw_f32(&w, v->peak); zxw_f32(&w, v->yprev);
    zxw_u32(&w, (uint32_t)v->sch);
    zxw_u64(&w, (uint64_t)v->last_edge);
    zxw_u32(&w, (uint32_t)v->tail_done);
    zxw_f32(&w, v->hyst);

    size_t total = w.n;
    int oom = w.oom;
    if (!oom && out && cap >= total) memcpy(out, w.p, total);
    zxw_free(&w);
    return oom ? 0 : total;
}

ZXTape *zx_tape_load_state(const uint8_t *data, size_t len, char *err, size_t errlen)
{
    if (err && errlen) err[0] = 0;
    ZXR r; zxr_init(&r, data, len);
    const uint8_t *magic = zxr_take(&r, 4);
    if (!magic || memcmp(magic, "ZXTS", 4)) { zx_set_err(err, errlen, "tape state: bad magic"); return NULL; }
    if (zxr_u8(&r) != TS_VERSION) { zx_set_err(err, errlen, "tape state: unsupported version"); return NULL; }
    ZXTapeFormat fmt = (ZXTapeFormat)zxr_u8(&r);
    uint32_t flen = zxr_u32(&r);
    const uint8_t *file = zxr_take(&r, flen);
    if (!file || fmt < ZX_TAPE_TAP || fmt > ZX_TAPE_WAV) { zx_set_err(err, errlen, "tape state: truncated"); return NULL; }
    ZXTape *t = zx_tape_open(file, flen, fmt, err, errlen);
    if (!t) return NULL;

    int playing = (int)zxr_u32(&r), ear = (int)zxr_u32(&r), cur = (int)zxr_u32(&r);
    int kind = (int)zxr_u32(&r), need_edge = (int)zxr_u32(&r);
    uint64_t remain = zxr_u64(&r);
    int nloops = (int)zxr_u32(&r);
    int ls[LOOP_MAX], lc[LOOP_MAX];
    for (int i = 0; i < LOOP_MAX; i++) { ls[i] = (int)zxr_u32(&r); lc[i] = (int)zxr_u32(&r); }
    int ncalls = (int)zxr_u32(&r);
    int cc[CALL_MAX], cn[CALL_MAX], ck[CALL_MAX];
    for (int i = 0; i < CALL_MAX; i++) { cc[i] = (int)zxr_u32(&r); cn[i] = (int)zxr_u32(&r); ck[i] = (int)zxr_u32(&r); }
    uint32_t had_csw = zxr_u32(&r);

    ZXGen g; memset(&g, 0, sizeof g);
#define RU() zxr_u32(&r)
    g.pilot = RU(); g.s1 = RU(); g.s2 = RU(); g.b0 = RU(); g.b1 = RU(); g.pilot_n = RU();
    uint32_t e_p = RU();
    g.len = RU(); g.used = RU();
    g.phase = (int)RU(); g.bit = (int)RU(); g.half = (int)RU();
    g.cnt = RU(); g.pos = RU();
    g.tone_len = RU(); g.idx = RU(); g.ts = RU(); g.rate = RU();
    g.total_bits = RU();
    g.pause_ms = RU(); g.pause_rest = RU(); g.ps = (int)RU();
    uint32_t e_pdefs = RU(), e_pstream = RU(), e_ddefs = RU(), e_dstream = RU();
    g.totp = RU(); g.totd = RU(); g.entry = RU(); g.rep_left = RU();
    g.didx = RU(); g.bitpos = RU();
    g.npp = (int)RU(); g.npd = (int)RU(); g.asp = (int)RU(); g.asd = (int)RU(); g.nb = (int)RU(); g.gphase = (int)RU();
    g.in_sym = (int)RU(); g.pidx = (int)RU(); g.maxp = (int)RU();
    uint32_t e_sym = RU();
#undef RU
    uint64_t wframe = zxr_u64(&r);
    float wmean = zxr_f32(&r), wpeak = zxr_f32(&r), wyprev = zxr_f32(&r);
    int wsch = (int)zxr_u32(&r);
    int64_t wlast = (int64_t)zxr_u64(&r);
    int wtail = (int)zxr_u32(&r);
    float whyst = zxr_f32(&r);
    if (r.bad) { zx_tape_free(t); zx_set_err(err, errlen, "tape state: truncated"); return NULL; }

    if (cur < 0 || cur > t->nblocks || kind < K_NONE || kind > K_WAV ||
        nloops < 0 || nloops > LOOP_MAX || ncalls < 0 || ncalls > CALL_MAX) {
        zx_tape_free(t); zx_set_err(err, errlen, "tape state: inconsistent position"); return NULL;
    }

    /* Rebuild the inflated CSW buffer of the running Z-RLE block, if any. */
    size_t csw_len = 0;
    if (kind == K_CSW && had_csw) {
        const ZXBlock *b = &t->blocks[cur];
        const uint8_t *p = t->data + b->off;
        if (cur >= t->nblocks || b->id != 0x18 || b->len < 10) { zx_tape_free(t); zx_set_err(err, errlen, "tape state: CSW block mismatch"); return NULL; }
        t->csw_buf = zx_inflate_zlib(p + 10, b->len - 10, &csw_len);
        if (!t->csw_buf) { zx_tape_free(t); zx_set_err(err, errlen, "tape state: cannot inflate CSW block"); return NULL; }
    }
    int bad = 0;
    g.p = ptr_dec(t, e_p, csw_len, &bad);
    g.pdefs = ptr_dec(t, e_pdefs, csw_len, &bad);
    g.pstream = ptr_dec(t, e_pstream, csw_len, &bad);
    g.ddefs = ptr_dec(t, e_ddefs, csw_len, &bad);
    g.dstream = ptr_dec(t, e_dstream, csw_len, &bad);
    g.sym = ptr_dec(t, e_sym, csw_len, &bad);
    if (bad) { zx_tape_free(t); zx_set_err(err, errlen, "tape state: bad pointer"); return NULL; }

    t->playing = playing ? 1 : 0; t->ear = ear ? 1 : 0; t->cur = cur; t->kind = kind;
    t->need_edge = need_edge ? 1 : 0; t->remain = remain;
    t->nloops = nloops; t->ncalls = ncalls;
    for (int i = 0; i < LOOP_MAX; i++) { t->loops[i].start = ls[i]; t->loops[i].count = lc[i]; }
    for (int i = 0; i < CALL_MAX; i++) { t->calls[i].call = cc[i]; t->calls[i].next = cn[i]; t->calls[i].n = ck[i]; }
    t->g = g;
    if (fmt == ZX_TAPE_WAV) {
        t->w.frame = (size_t)wframe; t->w.mean = wmean; t->w.peak = wpeak; t->w.yprev = wyprev;
        t->w.sch = wsch; t->w.last_edge = wlast; t->w.tail_done = wtail; t->w.hyst = whyst;
    }
    return t;
}
