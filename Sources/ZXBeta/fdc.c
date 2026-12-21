/* fdc.c - WD1793 as wired in the Beta 128 interface.
 *
 * The chip is evaluated lazily: every port access first runs all internal
 * events due up to the access time (zb_fdc_run), then performs the access.
 * Each command is a chain of timed events (steps, rotational latency, one
 * event per transferred byte), so DRQ rises on the exact T-state that the
 * disk would deliver the byte, and an unserviced DRQ becomes Lost Data.
 *
 * Disk rotation is a pure function of the clock: byte position p of the
 * track passes the head at (tstate mod 700000) == p * 112. The index pulse
 * is the first 2 ms of each revolution.
 */
#include "beta_internal.h"
#include <string.h>

#define NEVER UINT64_MAX
#define START_LAT 100u                  /* command acceptance latency, T */
#define SETTLE_T (15 * MS_T)

static const uint64_t step_rate[4] = { 6 * MS_T, 12 * MS_T, 20 * MS_T, 30 * MS_T };

/* status latch bits */
#define ST_SEEKERR 0x10
#define ST_CRC     0x08
#define ST_RNF     0x10
#define ST_LD      0x04
#define ST_RECTYPE 0x20

static Track *cur_track(ZXBeta *b)
{
    Disk *d = b->disk[b->drv];
    if (!d) return NULL;
    int c = b->phys[b->drv];
    if (c >= MAX_CYL) c = MAX_CYL - 1;
    return &d->trk[c][b->side & 1];
}

static int is_write_cmd(const ZXBeta *b)
{
    uint8_t c = b->cmd & 0xF0;
    return c == 0xA0 || c == 0xB0 || c == 0xF0;
}

static void set_idle(ZXBeta *b)
{
    b->xs = NULL;
    if (b->int_cond & 4) {
        b->state = S_IDXWAIT;
        b->evt = (b->now / REV_T + 1) * REV_T;
    } else {
        b->state = S_IDLE;
        b->evt = NEVER;
    }
}

static void finish(ZXBeta *b)
{
    b->busy = 0;
    b->intrq = 1;
    set_idle(b);
}

static void schedule_finish(ZXBeta *b, uint64_t when, uint8_t bits)
{
    b->fin_bits = bits;
    b->state = S_FINISH;
    b->evt = when;
}

/* Find the next ID field that passes under the head at or after t0.
 * mode 0: type II match (track, sector, optional side), 1: verify (track),
 * 2: any ID. Returns the sector, with *tstart = absolute time of its first
 * A1 sync byte; NULL if none (then *crcseen tells if a matching ID had a bad CRC). */
static Sector *search_id(ZXBeta *b, uint64_t t0, int mode, uint64_t *tstart, int *crcseen)
{
    Track *tr = cur_track(b);
    Sector *best = NULL;
    uint64_t bestd = 0;
    *crcseen = 0;
    if (!tr) return NULL;
    uint64_t rot = t0 % REV_T;
    for (int i = 0; i < tr->nsec; i++) {
        Sector *s = &tr->sec[i];
        if (mode == 0) {
            if (s->c != b->track || s->r != b->sector) continue;
            if ((b->cmd & 2) && (s->h != ((b->cmd >> 3) & 1))) continue;
        } else if (mode == 1) {
            if (s->c != b->track) continue;
        }
        if (mode != 2 && (s->flags & SF_IDCRC)) { *crcseen = 1; continue; }
        uint64_t d = ((uint64_t)s->pos * BYTE_T + REV_T - rot) % REV_T;
        if (!best || d < bestd) { best = s; bestd = d; }
    }
    if (best) *tstart = t0 + bestd;
    return best;
}

static void step_head(ZXBeta *b, int dir)
{
    int *p = &b->phys[b->drv];
    if (dir) { if (*p < MAX_CYL - 1) (*p)++; }
    else if (*p > 0) (*p)--;
}

static void begin_search(ZXBeta *b, int state)
{
    /* Search for the type II target ID starting at b->now. */
    uint64_t ts; int crcseen;
    Sector *s = search_id(b, b->now, 0, &ts, &crcseen);
    (void)state;
    if (!s) {
        schedule_finish(b, b->now + 5 * REV_T, crcseen ? ST_CRC : ST_RNF);
        return;
    }
    b->xs = s;
    b->idstart = ts;
    b->state = S_T2_ID;
    b->evt = ts + 10 * BYTE_T;
}

static void t1_after_move(ZXBeta *b)
{
    if (b->cmd & 4) {
        b->state = S_T1_VERIFY;
        b->evt = b->now + SETTLE_T;
    } else {
        finish(b);
    }
}

static void multi_or_finish(ZXBeta *b)
{
    if (b->cmd & 0x10) {
        b->sector++;
        b->state = S_T2_SEARCH;
        b->evt = b->now;
    } else finish(b);
}

static void process(ZXBeta *b)
{
    uint64_t now = b->now;
    switch (b->state) {
    case S_IDXWAIT:
        b->intrq = 1;
        b->evt = now + REV_T;
        break;

    case S_T1_STEP: {
        int k = b->cmd >> 4;
        uint64_t rate = step_rate[b->cmd & 3];
        if (k == 0) {                       /* restore */
            if (b->phys[b->drv] == 0) { b->track = 0; t1_after_move(b); }
            else if (b->steps >= 255) { b->st |= ST_SEEKERR; finish(b); }
            else { step_head(b, 0); b->dir = 0; b->steps++; b->evt = now + rate; }
        } else if (k == 1) {                /* seek */
            if (b->track == b->data) t1_after_move(b);
            else {
                b->dir = b->data > b->track;
                step_head(b, b->dir);
                b->track = (uint8_t)(b->track + (b->dir ? 1 : -1));
                b->evt = now + rate;
            }
        } else {                            /* step / step in / step out */
            if (k == 4 || k == 5) b->dir = 1;
            else if (k == 6 || k == 7) b->dir = 0;
            step_head(b, b->dir);
            if (b->cmd & 0x10) b->track = (uint8_t)(b->track + (b->dir ? 1 : -1));
            b->state = S_T1_AFTER;
            b->evt = now + rate;
        }
        break;
    }
    case S_T1_AFTER:
        t1_after_move(b);
        break;
    case S_T1_VERIFY: {
        uint64_t ts; int crcseen;
        Sector *s = b->disk[b->drv] ? search_id(b, now, 1, &ts, &crcseen) : NULL;
        if (!b->disk[b->drv]) crcseen = 0;
        if (s) schedule_finish(b, ts + 10 * BYTE_T, 0);
        else schedule_finish(b, now + 5 * REV_T, crcseen ? ST_CRC : ST_SEEKERR);
        break;
    }
    case S_FINISH:
        b->st |= b->fin_bits;
        finish(b);
        break;

    case S_T2_SEARCH:
        begin_search(b, 0);
        break;
    case S_T2_ID: {
        Sector *s = b->xs;
        uint64_t rel = ((uint64_t)s->dpos + TRACK_BYTES - s->pos) % TRACK_BYTES;
        uint64_t ds = b->idstart + rel * BYTE_T;
        if (ds < now) ds = now;
        if (s->flags & SF_NODATA) { schedule_finish(b, now + 43 * BYTE_T, ST_RNF); break; }
        b->xi = 0; b->xn = s->size;
        if ((b->cmd & 0xE0) == 0x80) {           /* read sector */
            if (s->flags & SF_DELETED) b->st |= ST_RECTYPE;
            b->state = S_RD_BYTE;
            b->evt = ds + BYTE_T;
        } else {                                 /* write sector */
            b->drq = 1;
            b->state = S_WR_BYTE;
            b->evt = ds;
        }
        break;
    }
    case S_RD_BYTE: {
        Sector *s = b->xs;
        if (b->drq) b->st |= ST_LD;
        b->data = s->data[b->xi++];
        b->drq = 1;
        if (b->xi < b->xn) b->evt = now + BYTE_T;
        else { b->state = S_RD_END; b->evt = now + 2 * BYTE_T; }
        break;
    }
    case S_RD_END:
        if (b->xs->flags & SF_DATACRC) { b->st |= ST_CRC; finish(b); }
        else multi_or_finish(b);
        break;
    case S_WR_BYTE: {
        Sector *s = b->xs;
        uint8_t v = 0;
        if (b->xi == 0) {
            s->flags = (uint8_t)(s->flags & ~(SF_DATACRC | SF_DELETED));
            if (b->cmd & 1) s->flags |= SF_DELETED;
            b->disk[b->drv]->dirty = 1;
            cur_track(b)->dirty = 1;
        }
        if (b->drq) b->st |= ST_LD; else v = b->data;
        s->data[b->xi++] = v;
        if (b->xi < b->xn) { b->drq = 1; b->evt = now + BYTE_T; }
        else { b->state = S_WR_END; b->evt = now + 3 * BYTE_T; }
        break;
    }
    case S_WR_END:
        multi_or_finish(b);
        break;

    case S_RA_SEARCH: {
        uint64_t ts; int crcseen;
        Sector *s = search_id(b, now, 2, &ts, &crcseen);
        if (!s) { schedule_finish(b, now + 5 * REV_T, ST_RNF); break; }
        b->rabuf[0] = s->c; b->rabuf[1] = s->h; b->rabuf[2] = s->r; b->rabuf[3] = s->n;
        uint8_t id[8] = { 0xA1, 0xA1, 0xA1, 0xFE, s->c, s->h, s->r, s->n };
        uint16_t crc = zb_crc16(0xFFFF, id, 8);
        if (s->flags & SF_IDCRC) crc ^= 0xFFFF;
        b->rabuf[4] = (uint8_t)(crc >> 8); b->rabuf[5] = (uint8_t)crc;
        b->xs = s;
        b->xi = 0;
        b->state = S_RA_BYTE;
        b->evt = ts + 5 * BYTE_T;
        break;
    }
    case S_RA_BYTE:
        if (b->drq) b->st |= ST_LD;
        b->data = b->rabuf[b->xi];
        if (b->xi == 0) b->sector = b->rabuf[0];
        b->drq = 1;
        b->xi++;
        if (b->xi < 6) b->evt = now + BYTE_T;
        else {
            if (b->xs->flags & SF_IDCRC) b->st |= ST_CRC;
            finish(b);
        }
        break;

    case S_RT_START: {
        uint64_t start = (now + REV_T - 1) / REV_T * REV_T;
        zb_track_build_raw(cur_track(b), b->trkbuf);
        b->tbase = start; b->xi = 0;
        b->state = S_RT_BYTE;
        b->evt = start + BYTE_T;
        break;
    }
    case S_RT_BYTE:
        if (b->drq) b->st |= ST_LD;
        b->data = b->trkbuf[b->xi++];
        b->drq = 1;
        if (b->xi < (int)TRACK_BYTES) b->evt = now + BYTE_T;
        else finish(b);
        break;

    case S_WT_START:
        b->drq = 1;
        b->state = S_WT_FIRST;
        b->evt = now + 3 * BYTE_T;
        break;
    case S_WT_FIRST:
        if (b->drq) { b->st |= ST_LD; finish(b); break; }
        b->wt_first = b->data;
        b->tbase = (now + REV_T - 1) / REV_T * REV_T;
        b->slot = 0; b->wt_prev_f5 = 0; b->wt_crc = 0xFFFF;
        memset(b->wtb, 0x4E, sizeof b->wtb);
        memset(b->wtf, 0, sizeof b->wtf);
        b->state = S_WT_BYTE;
        b->evt = b->tbase;
        break;
    case S_WT_BYTE: {
        uint8_t v;
        if (b->slot == 0) v = b->wt_first;
        else {
            if (b->drq) { b->st |= ST_LD; finish(b); break; }   /* aborted: track untouched */
            v = b->data;
        }
        int s = b->slot;
        uint8_t o = v, fl = 0;
        int f5 = 0;
        switch (v) {
        case 0xF5:
            o = 0xA1; fl = 1; f5 = 1;
            if (!b->wt_prev_f5) b->wt_crc = 0xFFFF;
            b->wt_crc = zb_crc16(b->wt_crc, &o, 1);
            break;
        case 0xF6: o = 0xC2; break;
        case 0xF7:
            b->wtb[s] = (uint8_t)(b->wt_crc >> 8);
            if (s + 1 < (int)TRACK_BYTES) b->wtb[s + 1] = (uint8_t)b->wt_crc;
            b->slot += 2;
            goto advance;
        default:
            b->wt_crc = zb_crc16(b->wt_crc, &o, 1);
        }
        b->wt_prev_f5 = f5;
        b->wtb[s] = o; b->wtf[s] = fl;
        b->slot++;
    advance:
        if (v != 0xF5) b->wt_prev_f5 = 0;
        if (b->slot < (int)TRACK_BYTES) { b->drq = 1; b->evt = b->tbase + (uint64_t)b->slot * BYTE_T; }
        else { b->state = S_WT_END; b->evt = b->tbase + TRACK_BYTES * (uint64_t)BYTE_T; }
        break;
    }
    case S_WT_END: {
        Track *tr = cur_track(b);
        Disk *d = b->disk[b->drv];
        zb_track_parse_stream(tr, b->wtb, b->wtf, TRACK_BYTES);
        tr->dirty = 1; d->dirty = 1;
        if (b->phys[b->drv] >= d->ncyl) d->ncyl = b->phys[b->drv] + 1;
        if (b->side && d->nsides < 2) d->nsides = 2;
        finish(b);
        break;
    }
    default:
        b->state = S_IDLE; b->evt = NEVER;
    }
}

void zb_fdc_run(ZXBeta *b, uint64_t t)
{
    if (t < b->clock) t = b->clock;
    b->clock = t;
    while (b->state != S_IDLE && b->evt <= t) {
        b->now = b->evt;
        process(b);
    }
    b->now = t;
}

void zb_fdc_abort(ZXBeta *b)
{
    if (b->busy && b->xs && b->state == S_WR_BYTE && b->xi > 0 && b->disk[b->drv])
        b->xs->flags |= SF_DATACRC;
    b->busy = 0;
    b->xs = NULL;
    b->state = S_IDLE;
    b->evt = NEVER;
}

void zb_fdc_reset(ZXBeta *b)
{
    b->cmd = 0; b->track = 0; b->sector = 1; b->data = 0; b->st = 0;
    b->drq = b->intrq = b->busy = 0;
    b->type1 = 1; b->hld = 0; b->dir = 1; b->int_cond = 0;
    b->state = S_IDLE; b->evt = NEVER; b->xs = NULL;
}

static void force_interrupt(ZXBeta *b, uint8_t cmd, uint64_t t)
{
    int was_busy = b->busy;
    zb_fdc_abort(b);
    if (!was_busy) { b->type1 = 1; b->st = 0; }
    b->cmd = cmd;
    b->int_cond = cmd & 0x0F;
    b->intrq = (cmd & 8) ? 1 : 0;
    b->now = t;
    set_idle(b);
}

static void start_command(ZXBeta *b, uint8_t cmd, uint64_t t)
{
    b->cmd = cmd;
    b->intrq = 0;
    b->int_cond = 0;
    b->busy = 1;
    b->st = 0;
    b->steps = 0;
    b->now = t;
    b->evt = t + START_LAT;
    if (!(cmd & 0x80)) {
        b->type1 = 1;
        b->hld = (cmd & 8) ? 1 : 0;
        if ((cmd >> 4) == 0) b->track = 0xFF;
        b->state = S_T1_STEP;
        return;
    }
    b->type1 = 0;
    b->drq = 0;
    int has = b->disk[b->drv] != NULL;
    b->hld = 1;
    if (!has) { schedule_finish(b, b->evt, 0); return; }          /* not ready */
    if (is_write_cmd(b) && b->wp[b->drv]) { schedule_finish(b, b->evt, 0); return; }
    if (cmd & 4) b->evt += SETTLE_T;                              /* E: 15 ms delay */
    switch (cmd & 0xF0) {
    case 0x80: case 0x90: case 0xA0: case 0xB0: b->state = S_T2_SEARCH; break;
    case 0xC0: b->state = S_RA_SEARCH; break;
    case 0xE0: b->state = S_RT_START; break;
    case 0xF0: b->state = S_WT_START; break;
    default: schedule_finish(b, b->evt, 0);   /* 0xD0 handled elsewhere */
    }
}

static uint8_t status_value(ZXBeta *b, uint64_t t)
{
    uint8_t s = 0;
    int has = b->disk[b->drv] != NULL;
    if (!has) s |= 0x80;
    if (b->type1) {
        s |= b->st & 0x18;
        if (has && b->wp[b->drv]) s |= 0x40;
        if (b->hld && b->hlt) s |= 0x20;
        if (b->phys[b->drv] == 0) s |= 0x04;
        if (has && (t % REV_T) < INDEX_PULSE_T) s |= 0x02;
    } else {
        s |= b->st & 0x3C;
        if (is_write_cmd(b) && b->wp[b->drv]) s |= 0x40;
        if (b->drq) s |= 0x02;
    }
    if (b->busy) s |= 1;
    return s;
}

uint8_t zb_fdc_read(ZXBeta *b, int reg, uint64_t t)
{
    zb_fdc_run(b, t);
    switch (reg) {
    case 0: b->intrq = 0; return status_value(b, t);
    case 1: return b->track;
    case 2: return b->sector;
    default: b->drq = 0; return b->data;
    }
}

void zb_fdc_write(ZXBeta *b, int reg, uint8_t v, uint64_t t)
{
    zb_fdc_run(b, t);
    switch (reg) {
    case 0:
        if ((v & 0xF0) == 0xD0) force_interrupt(b, v, t);
        else if (!b->busy) start_command(b, v, t);
        break;
    case 1: b->track = v; break;
    case 2: b->sector = v; break;
    default: b->data = v; b->drq = 0; break;
    }
}

void zb_fdc_sysreg(ZXBeta *b, uint8_t v, uint64_t t)
{
    zb_fdc_run(b, t);
    int was_reset = b->in_reset;
    b->sys = v;
    b->drv = v & 3;
    b->hlt = (v >> 3) & 1;
    b->side = (v & 0x10) ? 0 : 1;
    b->in_reset = !(v & 4);
    if (b->in_reset) {
        if (!was_reset) {
            int keep_trk = b->track;
            (void)keep_trk;
            zb_fdc_abort(b);
            zb_fdc_reset(b);
            b->track = 0;
        }
    } else if (was_reset) {
        /* MR released: the chip executes a Restore (0x03) and sets sector = 1. */
        b->sector = 1;
        start_command(b, 0x03, t);
        b->track = 0;
    }
}
