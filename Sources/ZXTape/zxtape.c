/*
 * zxtape.c - tape playback engine.
 *
 * Every format is turned into a lazily generated sequence of pulses. A pulse
 * has a level and a duration in T-states. `remain` is the number of T-states
 * left in the current pulse; when time moves past it, fetch() starts the next
 * pulse (possibly entering the next block). Nothing is expanded in memory.
 *
 * Timing convention: a pulse boundary at time T becomes visible at T+1, i.e.
 * advance(remain) still returns the old level, advance(remain + 1) the new one.
 * Pulse *widths* are exact.
 */
#include "zxtape_internal.h"

#define PAUSE_TS_PER_MS 3500u
#define GUARD_LIMIT 2000000

/* ------------------------------------------------------------------------- */
/* Pulse emission                                                            */
/* ------------------------------------------------------------------------- */

static int emit_toggle(ZXTape *t, uint64_t d)
{
    if (d) t->ear ^= 1;
    t->remain = d;
    t->need_edge = 1;
    return 1;
}

static int emit_level(ZXTape *t, int level, uint64_t d)
{
    t->ear = level & 1;
    t->remain = d;
    t->need_edge = 1;
    return 1;
}

/* Starts the pause that follows a block. Returns 0 (block finished) when
 * there is no pause, 2 (re-dispatch) otherwise. */
static int start_pause(ZXTape *t, uint32_t ms)
{
    if (!ms) {
        t->kind = K_NONE;
        return 0;
    }
    ZXGen *g = &t->g;
    uint64_t total = (uint64_t)ms * PAUSE_TS_PER_MS;
    g->ps = t->need_edge ? 0 : 1;
    g->pause_rest = (uint32_t)(t->need_edge ? total - PAUSE_TS_PER_MS : total);
    t->kind = K_PAUSE;
    return 2;
}

static int step_pause(ZXTape *t)
{
    ZXGen *g = &t->g;
    if (g->ps == 0) {
        g->ps = 1;
        t->ear ^= 1;               /* final 1 ms edge */
        t->remain = PAUSE_TS_PER_MS;
        return 1;
    }
    if (g->ps == 1) {
        g->ps = 2;
        if (g->pause_rest) {
            t->ear = 0;
            t->remain = g->pause_rest;
            return 1;
        }
    }
    t->ear = 0;
    t->need_edge = 0;
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Generators                                                                */
/* ------------------------------------------------------------------------- */

static int step_data(ZXTape *t)
{
    ZXGen *g = &t->g;
    for (;;) {
        switch (g->phase) {
        case 0:
            if (g->cnt < g->pilot_n) { g->cnt++; return emit_toggle(t, g->pilot); }
            g->phase = 1;
            break;
        case 1:
            g->phase = 2;
            if (g->s1) return emit_toggle(t, g->s1);
            break;
        case 2:
            g->phase = 3; g->pos = 0; g->bit = 0; g->half = 0;
            if (g->s2) return emit_toggle(t, g->s2);
            break;
        default: {
            if (g->pos >= g->len) return start_pause(t, g->pause_ms);
            uint32_t nb = (g->pos == g->len - 1) ? g->used : 8;
            if ((uint32_t)g->bit >= nb) { g->pos++; g->bit = 0; g->half = 0; break; }
            int v = (g->p[g->pos] >> (7 - g->bit)) & 1;
            uint32_t d = v ? g->b1 : g->b0;
            if (g->half == 0) g->half = 1; else { g->half = 0; g->bit++; }
            return emit_toggle(t, d);
        }
        }
    }
}

static int step_tone(ZXTape *t)
{
    ZXGen *g = &t->g;
    if (g->cnt) { g->cnt--; return emit_toggle(t, g->tone_len); }
    return 0;
}

static int step_pulses(ZXTape *t)
{
    ZXGen *g = &t->g;
    if (g->idx < g->cnt) {
        uint32_t d = rd16(g->p + 1 + 2 * g->idx);
        g->idx++;
        return emit_toggle(t, d);
    }
    return 0;
}

static inline int direct_bit(const uint8_t *p, uint32_t pos)
{
    return (p[pos >> 3] >> (7 - (pos & 7))) & 1;
}

static int step_direct(ZXTape *t)
{
    ZXGen *g = &t->g;
    if (g->pos >= g->total_bits) return start_pause(t, g->pause_ms);
    int lvl = direct_bit(g->p, g->pos);
    uint32_t run = 1;
    while (g->pos + run < g->total_bits && direct_bit(g->p, g->pos + run) == lvl && run < 0x1000000u) run++;
    g->pos += run;
    return emit_level(t, lvl, (uint64_t)run * g->ts);
}

static int step_csw(ZXTape *t)
{
    ZXGen *g = &t->g;
    if (g->pos >= g->len) return start_pause(t, g->pause_ms);
    uint32_t cnt = g->p[g->pos++];
    if (cnt == 0) {
        if (g->pos + 4 > g->len) { g->pos = g->len; return start_pause(t, g->pause_ms); }
        cnt = rd32(g->p + g->pos);
        g->pos += 4;
    }
    uint64_t d = ((uint64_t)cnt * ZX_TAPE_CLOCK + g->rate / 2) / g->rate;
    return emit_toggle(t, d);
}

/* Block 0x19 symbol handling */
static void gen_start_symbol(ZXGen *g, const uint8_t *defs, int idx, int maxp)
{
    g->sym = defs + (size_t)idx * (1 + 2 * (size_t)maxp);
    g->maxp = maxp;
    g->pidx = 0;
    g->in_sym = 1;
}

static int step_gen(ZXTape *t)
{
    ZXGen *g = &t->g;
    for (;;) {
        if (g->in_sym) {
            if (g->pidx < g->maxp) {
                uint32_t d = rd16(g->sym + 1 + 2 * g->pidx);
                if (d == 0) { g->in_sym = 0; continue; }
                int first = g->pidx == 0;
                g->pidx++;
                if (first) {
                    switch (g->sym[0] & 3) {
                    case 0: return emit_toggle(t, d);
                    case 1: return emit_level(t, t->ear, d);
                    case 2: return emit_level(t, 0, d);
                    default: return emit_level(t, 1, d);
                    }
                }
                return emit_toggle(t, d);
            }
            g->in_sym = 0;
        }
        if (g->gphase == 0) {
            if (g->rep_left == 0) {
                if (g->entry >= g->totp) { g->gphase = 1; continue; }
                const uint8_t *e = g->pstream + (size_t)g->entry * 3;
                g->entry++;
                g->rep_left = rd16(e + 1);
                if (e[0] >= g->asp) g->rep_left = 0;
                g->sym = g->pdefs + (size_t)e[0] * (1 + 2 * (size_t)g->npp);
                continue;
            }
            g->rep_left--;
            g->pidx = 0;
            g->in_sym = 1;
            g->maxp = g->npp;
            continue;
        }
        /* data phase */
        if (g->didx >= g->totd) return start_pause(t, g->pause_ms);
        uint32_t sym = 0;
        for (int i = 0; i < g->nb; i++) {
            uint32_t bp = g->bitpos++;
            sym = (sym << 1) | ((g->dstream[bp >> 3] >> (7 - (bp & 7))) & 1u);
        }
        g->didx++;
        if ((int)sym >= g->asd) continue;
        gen_start_symbol(g, g->ddefs, (int)sym, g->npd);
    }
}

static int step(ZXTape *t)
{
    switch (t->kind) {
    case K_DATA:   return step_data(t);
    case K_TONE:   return step_tone(t);
    case K_PULSES: return step_pulses(t);
    case K_DIRECT: return step_direct(t);
    case K_CSW:    return step_csw(t);
    case K_GEN:    return step_gen(t);
    case K_PAUSE:  return step_pause(t);
    case K_WAV:    return zx_wav_step(t);
    default:       return 0;
    }
}

/* ------------------------------------------------------------------------- */
/* Block entry                                                               */
/* ------------------------------------------------------------------------- */

static void setup_data(ZXTape *t, uint32_t pilot, uint32_t s1, uint32_t s2,
                       uint32_t b0, uint32_t b1, uint32_t pilot_n, uint32_t used,
                       uint32_t pause, const uint8_t *p, uint32_t len)
{
    ZXGen *g = &t->g;
    memset(g, 0, sizeof *g);
    g->pilot = pilot; g->s1 = s1; g->s2 = s2; g->b0 = b0; g->b1 = b1;
    g->pilot_n = pilot_n;
    g->used = (used >= 1 && used <= 8) ? used : 8;
    g->pause_ms = pause;
    g->p = p; g->len = len;
    t->kind = K_DATA;
}

static void free_csw(ZXTape *t)
{
    free(t->csw_buf);
    t->csw_buf = NULL;
}

/* Processes the block at t->cur. Returns:
 *   1  a pulse generator is now active (t->kind != K_NONE; cur unchanged)
 *   0  the block was a meta/skipped block; t->cur has been moved on
 *  -1  playback must stop (t->cur has been moved on) */
static int enter_block(ZXTape *t)
{
    ZXBlock *b = &t->blocks[t->cur];
    const uint8_t *p = t->data + b->off;
    uint32_t n = b->len;
    int next = t->cur + 1;
    free_csw(t);

    switch (b->id) {
    case ID_TAP: {
        if (n == 0) break;
        setup_data(t, 2168, 667, 735, 855, 1710, p[0] < 128 ? 8063 : 3223, 8, 1000, p, n);
        return 1;
    }
    case 0x10: {
        if (n < 4) break;
        uint32_t l = rd16(p + 2);
        if (l > n - 4) l = n - 4;
        setup_data(t, 2168, 667, 735, 855, 1710, (l && p[4] >= 128) ? 3223 : 8063, 8, rd16(p), p + 4, l);
        return 1;
    }
    case 0x11: {
        if (n < 18) break;
        uint32_t l = rd24(p + 15);
        if (l > n - 18) l = n - 18;
        setup_data(t, rd16(p), rd16(p + 2), rd16(p + 4), rd16(p + 6), rd16(p + 8),
                   rd16(p + 10), p[12], rd16(p + 13), p + 18, l);
        return 1;
    }
    case 0x12: {
        if (n < 4) break;
        memset(&t->g, 0, sizeof t->g);
        t->g.tone_len = rd16(p);
        t->g.cnt = rd16(p + 2);
        t->kind = K_TONE;
        return 1;
    }
    case 0x13: {
        if (n < 1) break;
        memset(&t->g, 0, sizeof t->g);
        uint32_t cnt = p[0];
        if (cnt > (n - 1) / 2) cnt = (n - 1) / 2;
        t->g.cnt = cnt;
        t->g.p = p;
        t->kind = K_PULSES;
        return 1;
    }
    case 0x14: {
        if (n < 10) break;
        uint32_t l = rd24(p + 7);
        if (l > n - 10) l = n - 10;
        setup_data(t, 0, 0, 0, rd16(p), rd16(p + 2), 0, p[4], rd16(p + 5), p + 10, l);
        return 1;
    }
    case 0x15: {
        if (n < 8) break;
        uint32_t l = rd24(p + 5);
        if (l > n - 8) l = n - 8;
        memset(&t->g, 0, sizeof t->g);
        t->g.ts = rd16(p);
        t->g.pause_ms = rd16(p + 2);
        t->g.p = p + 8;
        t->g.len = l;
        uint32_t used = p[4];
        if (used < 1 || used > 8) used = 8;
        t->g.total_bits = l ? (l - 1) * 8 + used : 0;
        t->kind = K_DIRECT;
        return 1;
    }
    case 0x18: {
        if (n < 10) break;
        uint32_t rate = rd24(p + 2);
        uint32_t comp = p[5];
        if (rate == 0) break;
        memset(&t->g, 0, sizeof t->g);
        t->g.pause_ms = rd16(p);
        t->g.rate = rate;
        if (comp == 1) {
            t->g.p = p + 10;
            t->g.len = n - 10;
        } else if (comp == 2) {
            size_t out = 0;
            uint8_t *buf = zx_inflate_zlib(p + 10, n - 10, &out);
            if (!buf) break;
            t->csw_buf = buf;
            t->g.p = buf;
            t->g.len = (uint32_t)out;
        } else break;
        t->kind = K_CSW;
        return 1;
    }
    case 0x19: {
        if (n < 14) break;
        uint32_t pause = rd16(p), totp = rd32(p + 2), totd = rd32(p + 8);
        int npp = p[6], asp = p[7], npd = p[12], asd = p[13];
        if (totp && asp == 0) asp = 256;
        if (totd && asd == 0) asd = 256;
        int nb = 0;
        while (totd && (1 << nb) < asd) nb++;
        uint64_t need = 14;
        uint64_t pdef = totp ? (uint64_t)asp * (1 + 2u * npp) : 0;
        uint64_t pstr = (uint64_t)totp * 3;
        uint64_t ddef = totd ? (uint64_t)asd * (1 + 2u * npd) : 0;
        uint64_t dstr = ((uint64_t)totd * nb + 7) / 8;
        need += pdef + pstr + ddef + dstr;
        if (need > n) break;
        memset(&t->g, 0, sizeof t->g);
        ZXGen *g = &t->g;
        g->pause_ms = pause;
        g->totp = totp; g->totd = totd;
        g->npp = npp; g->npd = npd; g->asp = asp; g->asd = asd; g->nb = nb;
        const uint8_t *q = p + 14;
        g->pdefs = q;   q += pdef;
        g->pstream = q; q += pstr;
        g->ddefs = q;   q += ddef;
        g->dstream = q;
        g->gphase = totp ? 0 : 1;
        t->kind = K_GEN;
        return 1;
    }
    case 0x20: {
        if (n < 2) break;
        uint32_t ms = rd16(p);
        if (ms == 0) { t->cur = next; return -1; }   /* stop the tape */
        memset(&t->g, 0, sizeof t->g);
        start_pause(t, ms);
        return 1;
    }
    case 0x23: {
        if (n < 2) break;
        int target = t->cur + (int)(int16_t)rd16(p);
        if (target < 0) target = 0;
        if (target > t->nblocks) target = t->nblocks;
        t->cur = target;
        return 0;
    }
    case 0x24: {
        if (n < 2) break;
        if (t->nloops < LOOP_MAX) {
            t->loops[t->nloops].start = next;
            t->loops[t->nloops].count = (int)rd16(p);
            t->nloops++;
        }
        break;
    }
    case 0x25: {
        if (t->nloops > 0) {
            int i = t->nloops - 1;
            if (--t->loops[i].count > 0) { t->cur = t->loops[i].start; return 0; }
            t->nloops--;
        }
        break;
    }
    case 0x26: {
        if (n < 1) break;
        int cnt = p[0];
        if (cnt > (int)((n - 1) / 2)) cnt = (int)((n - 1) / 2);
        if (cnt == 0 || t->ncalls >= CALL_MAX) break;
        t->calls[t->ncalls].call = t->cur;
        t->calls[t->ncalls].next = 0;
        t->calls[t->ncalls].n = cnt;
        t->ncalls++;
        int target = t->cur + (int)(int16_t)rd16(p + 1);
        if (target < 0) target = 0;
        if (target > t->nblocks) target = t->nblocks;
        t->cur = target;
        return 0;
    }
    case 0x27: {
        if (t->ncalls > 0) {
            int i = t->ncalls - 1;
            int call = t->calls[i].call;
            if (++t->calls[i].next < t->calls[i].n) {
                const uint8_t *cp = t->data + t->blocks[call].off;
                int target = call + (int)(int16_t)rd16(cp + 1 + 2 * t->calls[i].next);
                if (target < 0) target = 0;
                if (target > t->nblocks) target = t->nblocks;
                t->cur = target;
            } else {
                t->ncalls--;
                t->cur = call + 1;
            }
            return 0;
        }
        break;
    }
    case 0x2A:
        t->cur = next;
        return -1;                       /* we are a 48K machine: stop */
    case 0x2B:
        if (n >= 1) t->ear = p[0] ? 1 : 0;
        break;
    case ID_WAV:
        t->kind = K_WAV;
        return 1;
    default:
        break;                           /* info / select / glue / unknown: skip */
    }
    t->cur = next;
    return 0;
}

/* Advances to the next pulse. Returns 1 with t->remain > 0, or 0 when the
 * tape ended or stopped (t->playing cleared). */
static int fetch(ZXTape *t)
{
    int guard = 0;
    for (;;) {
        if (t->kind != K_NONE) {
            int r = step(t);
            if (r == 1) {
                if (t->remain > 0) return 1;
                if (++guard > GUARD_LIMIT) { t->playing = 0; return 0; }
                continue;
            }
            if (r == 2) continue;
            t->kind = K_NONE;
            t->cur++;
            continue;
        }
        if (t->cur >= t->nblocks) {
            t->playing = 0;
            return 0;
        }
        if (++guard > GUARD_LIMIT) {
            t->playing = 0;
            return 0;
        }
        int r = enter_block(t);
        if (r < 0) {
            t->kind = K_NONE;
            t->playing = 0;
            return 0;
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Public API                                                                */
/* ------------------------------------------------------------------------- */

static void reset_play(ZXTape *t)
{
    t->kind = K_NONE;
    t->remain = 0;
    t->ear = 0;
    t->need_edge = 0;
    t->nloops = 0;
    t->ncalls = 0;
    free_csw(t);
    if (t->fmt == ZX_TAPE_WAV) zx_wav_reset(t);
}

ZXTape *zx_tape_open(const uint8_t *data, size_t len, ZXTapeFormat fmt,
                     char *err, size_t errlen)
{
    if (err && errlen) err[0] = 0;
    if (!data || len == 0) { zx_set_err(err, errlen, "empty file"); return NULL; }
    if (fmt == ZX_TAPE_AUTO) {
        if (len >= 10 && memcmp(data, "ZXTape!\x1a", 8) == 0) fmt = ZX_TAPE_TZX;
        else if (len >= 12 && memcmp(data, "RIFF", 4) == 0 && memcmp(data + 8, "WAVE", 4) == 0) fmt = ZX_TAPE_WAV;
        else fmt = ZX_TAPE_TAP;
    }
    ZXTape *t = (ZXTape *)calloc(1, sizeof *t);
    if (!t) { zx_set_err(err, errlen, "out of memory"); return NULL; }
    t->data = (uint8_t *)malloc(len);
    if (!t->data) { free(t); zx_set_err(err, errlen, "out of memory"); return NULL; }
    memcpy(t->data, data, len);
    t->len = len;
    t->fmt = fmt;
    int ok = 0;
    switch (fmt) {
    case ZX_TAPE_TAP: ok = zx_parse_tap(t, err, errlen); break;
    case ZX_TAPE_TZX: ok = zx_parse_tzx(t, err, errlen); break;
    case ZX_TAPE_WAV: ok = zx_parse_wav(t, err, errlen); break;
    default: zx_set_err(err, errlen, "unknown format"); break;
    }
    if (!ok) { zx_tape_free(t); return NULL; }
    reset_play(t);
    return t;
}

void zx_tape_free(ZXTape *t)
{
    if (!t) return;
    free(t->csw_buf);
    free(t->blocks);
    free(t->data);
    free(t);
}

ZXTapeFormat zx_tape_format(const ZXTape *t) { return t->fmt; }

int zx_tape_at_end(const ZXTape *t)
{
    return t->cur >= t->nblocks && t->kind == K_NONE;
}

void zx_tape_play(ZXTape *t)
{
    if (!t || zx_tape_at_end(t)) return;
    t->playing = 1;
}

void zx_tape_stop(ZXTape *t) { if (t) t->playing = 0; }
int  zx_tape_is_playing(const ZXTape *t) { return t ? t->playing : 0; }

void zx_tape_seek_block(ZXTape *t, int index)
{
    if (!t) return;
    if (index < 0) index = 0;
    if (index > t->nblocks) index = t->nblocks;
    if (t->fmt == ZX_TAPE_WAV) index = 0;
    reset_play(t);
    t->cur = index;
}

void zx_tape_rewind(ZXTape *t) { zx_tape_seek_block(t, 0); }

int zx_tape_advance(ZXTape *t, uint32_t tstates)
{
    if (!t->playing) return t->ear;
    if (tstates <= t->remain) {
        t->remain -= tstates;
        return t->ear;
    }
    uint64_t left = tstates;
    while (left > t->remain) {
        left -= t->remain;
        t->remain = 0;
        if (!fetch(t)) return t->ear;
    }
    t->remain -= left;
    return t->ear;
}

int zx_tape_ear(const ZXTape *t) { return t->ear; }

int zx_tape_next_edge(ZXTape *t, uint32_t max_tstates, uint32_t *elapsed)
{
    uint64_t total = 0;
    int start = t->ear;
    if (elapsed) *elapsed = 0;
    while (t->playing && total < max_tstates) {
        uint64_t step_ts = t->remain + 1;
        if (total + step_ts > max_tstates) {
            zx_tape_advance(t, (uint32_t)(max_tstates - total));
            total = max_tstates;
            break;
        }
        zx_tape_advance(t, (uint32_t)step_ts);
        total += step_ts;
        if (t->ear != start) {
            if (elapsed) *elapsed = (uint32_t)total;
            return 1;
        }
    }
    if (elapsed) *elapsed = (uint32_t)total;
    return 0;
}

int zx_tape_block_count(const ZXTape *t) { return t->nblocks; }

const char *zx_tape_block_desc(const ZXTape *t, int index)
{
    if (!t || index < 0 || index >= t->nblocks) return "";
    return t->blocks[index].desc;
}

int zx_tape_current_block(const ZXTape *t)
{
    if (t->cur >= t->nblocks) return t->nblocks ? t->nblocks - 1 : 0;
    return t->cur;
}

int zx_tape_take_data_block(ZXTape *t, const uint8_t **data, size_t *len)
{
    if (!t || t->fmt == ZX_TAPE_WAV) return 0;
    if (t->kind == K_PAUSE) {            /* abandon the running pause */
        t->kind = K_NONE;
        t->cur++;
    } else if (t->kind != K_NONE) {
        return 0;
    }
    t->remain = 0;
    t->ear = 0;
    t->need_edge = 0;
    for (int guard = 0; guard < GUARD_LIMIT; guard++) {
        if (t->cur >= t->nblocks) return 0;
        ZXBlock *b = &t->blocks[t->cur];
        const uint8_t *p = t->data + b->off;
        uint32_t n = b->len;
        const uint8_t *found = NULL;
        uint32_t flen = 0;
        switch (b->id) {
        case ID_TAP:
            found = p; flen = n;
            break;
        case 0x10:
            if (n >= 4) { found = p + 4; flen = rd16(p + 2); if (flen > n - 4) flen = n - 4; }
            break;
        case 0x11:
            if (n >= 18 && rd16(p) == 2168 && rd16(p + 2) == 667 && rd16(p + 4) == 735 &&
                rd16(p + 6) == 855 && rd16(p + 8) == 1710 && p[12] == 8) {
                found = p + 18; flen = rd24(p + 15); if (flen > n - 18) flen = n - 18;
            } else return 0;
            break;
        case 0x12: case 0x13: case 0x14: case 0x15: case 0x18: case 0x19:
            return 0;
        case 0x20: case 0x2A: case ID_BAD:
            t->cur++;
            continue;
        default:
            if (enter_block(t) != 0) return 0;
            continue;
        }
        if (!found) { t->cur++; continue; }
        if (flen == 0) { t->cur++; continue; }
        *data = found;
        *len = flen;
        t->cur++;
        return 1;
    }
    return 0;
}

void zx_tape_set_wav_hysteresis(ZXTape *t, float h)
{
    if (!t) return;
    if (h < 0.0f) h = 0.0f;
    if (h > 0.95f) h = 0.95f;
    t->w.hyst = h;
}
