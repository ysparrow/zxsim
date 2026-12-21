/*
 * state.c - Beta 128 / WD1793 state serialisation.
 *
 * Blob layout (little endian):
 *   "ZXBS" u8 version(1)
 *   interface: interleave, sys, drv, side, hlt, in_reset
 *   per drive 0..3: present, write protect, head cylinder; if present the
 *     whole disk model (geometry, dirty flags, every track and sector with its
 *     ID, flags, positions and data), so modified disks, deleted-data marks and
 *     CRC errors survive exactly
 *   FDC: registers, state machine, event times, transfer position (the current
 *     sector is stored as drive/cylinder/side/index), track buffers.
 */
#include "beta_internal.h"
#include "zxser.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define BS_VERSION 1

static void seterr(char *err, size_t n, const char *msg)
{
    if (err && n) snprintf(err, n, "%s", msg);
}

/* Where does sector pointer xs live? */
static int locate_sector(const ZXBeta *b, const Sector *xs, int *drive, int *cyl, int *side, int *idx)
{
    if (!xs) return 0;
    for (int d = 0; d < 4; d++) {
        const Disk *dk = b->disk[d];
        if (!dk) continue;
        for (int c = 0; c < MAX_CYL; c++)
            for (int s = 0; s < 2; s++) {
                const Track *t = &dk->trk[c][s];
                if (xs >= t->sec && xs < t->sec + MAX_SEC) {
                    *drive = d; *cyl = c; *side = s; *idx = (int)(xs - t->sec);
                    return 1;
                }
            }
    }
    return 0;
}

size_t zx_beta_save_state(const ZXBeta *b, uint8_t *out, size_t cap)
{
    if (!b) return 0;
    ZXW w; zxw_init(&w);
    zxw_bytes(&w, "ZXBS", 4);
    zxw_u8(&w, BS_VERSION);
    zxw_u32(&w, (uint32_t)b->interleave);
    zxw_u8(&w, b->sys);
    zxw_u32(&w, (uint32_t)b->drv); zxw_u32(&w, (uint32_t)b->side);
    zxw_u32(&w, (uint32_t)b->hlt); zxw_u32(&w, (uint32_t)b->in_reset);

    for (int d = 0; d < 4; d++) {
        const Disk *dk = b->disk[d];
        zxw_u8(&w, dk ? 1 : 0);
        zxw_u8(&w, (uint32_t)b->wp[d]);
        zxw_u32(&w, (uint32_t)b->phys[d]);
        if (!dk) continue;
        zxw_u32(&w, (uint32_t)dk->ncyl); zxw_u32(&w, (uint32_t)dk->nsides); zxw_u32(&w, (uint32_t)dk->dirty);
        for (int c = 0; c < MAX_CYL; c++)
            for (int s = 0; s < 2; s++) {
                const Track *t = &dk->trk[c][s];
                zxw_u8(&w, (uint32_t)t->nsec);
                zxw_u8(&w, t->dirty);
                for (int i = 0; i < t->nsec; i++) {
                    const Sector *sc = &t->sec[i];
                    zxw_u8(&w, sc->c); zxw_u8(&w, sc->h); zxw_u8(&w, sc->r); zxw_u8(&w, sc->n); zxw_u8(&w, sc->flags);
                    zxw_u16(&w, sc->pos); zxw_u16(&w, sc->dpos); zxw_u16(&w, sc->size);
                    zxw_bytes(&w, sc->data, sc->size);
                }
            }
    }

    zxw_u8(&w, b->cmd); zxw_u8(&w, b->track); zxw_u8(&w, b->sector); zxw_u8(&w, b->data); zxw_u8(&w, b->st);
    zxw_u32(&w, (uint32_t)b->drq); zxw_u32(&w, (uint32_t)b->intrq); zxw_u32(&w, (uint32_t)b->busy);
    zxw_u32(&w, (uint32_t)b->type1); zxw_u32(&w, (uint32_t)b->hld); zxw_u32(&w, (uint32_t)b->dir);
    zxw_u32(&w, (uint32_t)b->int_cond); zxw_u32(&w, (uint32_t)b->state);
    zxw_u64(&w, b->evt); zxw_u64(&w, b->now); zxw_u64(&w, b->clock);
    zxw_u32(&w, (uint32_t)b->steps); zxw_u8(&w, b->fin_bits);
    int xd = -1, xc = -1, xsd = -1, xx = -1;
    if (!locate_sector(b, b->xs, &xd, &xc, &xsd, &xx)) xd = xc = xsd = xx = -1;
    zxw_u32(&w, (uint32_t)xd); zxw_u32(&w, (uint32_t)xc); zxw_u32(&w, (uint32_t)xsd); zxw_u32(&w, (uint32_t)xx);
    zxw_u32(&w, (uint32_t)b->xi); zxw_u32(&w, (uint32_t)b->xn);
    zxw_u64(&w, b->idstart); zxw_u64(&w, b->tbase);
    zxw_bytes(&w, b->rabuf, sizeof b->rabuf);
    zxw_u32(&w, (uint32_t)b->slot); zxw_u8(&w, b->wt_first); zxw_u16(&w, b->wt_crc); zxw_u32(&w, (uint32_t)b->wt_prev_f5);
    zxw_bytes(&w, b->trkbuf, sizeof b->trkbuf);
    zxw_bytes(&w, b->wtb, sizeof b->wtb);
    zxw_bytes(&w, b->wtf, sizeof b->wtf);

    size_t total = w.n;
    int oom = w.oom;
    if (!oom && out && cap >= total) memcpy(out, w.p, total);
    zxw_free(&w);
    return oom ? 0 : total;
}

int zx_beta_load_state(ZXBeta *b, const uint8_t *data, size_t len, char *err, size_t errlen)
{
    if (err && errlen) err[0] = 0;
    if (!b) return 0;
    ZXR r; zxr_init(&r, data, len);
    const uint8_t *magic = zxr_take(&r, 4);
    if (!magic || memcmp(magic, "ZXBS", 4)) { seterr(err, errlen, "disk interface state: bad magic"); return 0; }
    if (zxr_u8(&r) != BS_VERSION) { seterr(err, errlen, "disk interface state: unsupported version"); return 0; }

    ZXBeta *n = (ZXBeta *)calloc(1, sizeof *n);
    if (!n) { seterr(err, errlen, "out of memory"); return 0; }
    const char *fail = NULL;
    n->interleave = zxr_i32(&r);
    n->sys = (uint8_t)zxr_u8(&r);
    n->drv = zxr_i32(&r); n->side = zxr_i32(&r); n->hlt = zxr_i32(&r); n->in_reset = zxr_i32(&r);
    if (n->interleave < 1 || n->interleave > 16 || (unsigned)n->drv > 3 || (unsigned)n->side > 1) fail = "disk interface state: bad values";

    for (int d = 0; d < 4 && !fail; d++) {
        int present = (int)zxr_u8(&r);
        n->wp[d] = (int)zxr_u8(&r);
        n->phys[d] = zxr_i32(&r);
        if (n->phys[d] < 0 || n->phys[d] >= MAX_CYL) { fail = "disk interface state: bad head position"; break; }
        if (!present) continue;
        int ncyl = zxr_i32(&r), nsides = zxr_i32(&r), dirty = zxr_i32(&r);
        if (ncyl < 1 || ncyl > MAX_CYL || nsides < 1 || nsides > 2) { fail = "disk interface state: bad disk geometry"; break; }
        Disk *dk = zb_disk_new(ncyl, nsides);
        if (!dk) { fail = "out of memory"; break; }
        n->disk[d] = dk;
        dk->dirty = dirty;
        for (int c = 0; c < MAX_CYL && !fail; c++)
            for (int s = 0; s < 2 && !fail; s++) {
                Track *t = &dk->trk[c][s];
                unsigned ns = zxr_u8(&r);
                t->dirty = (uint8_t)zxr_u8(&r);
                if (ns > MAX_SEC) { fail = "disk interface state: too many sectors"; break; }
                for (unsigned i = 0; i < ns; i++) {
                    Sector *sc = &t->sec[i];
                    sc->c = (uint8_t)zxr_u8(&r); sc->h = (uint8_t)zxr_u8(&r); sc->r = (uint8_t)zxr_u8(&r);
                    sc->n = (uint8_t)zxr_u8(&r); sc->flags = (uint8_t)zxr_u8(&r);
                    sc->pos = (uint16_t)zxr_u16(&r); sc->dpos = (uint16_t)zxr_u16(&r); sc->size = (uint16_t)zxr_u16(&r);
                    t->nsec = (int)i + 1;                 /* so a failure frees what exists */
                    const uint8_t *src = zxr_take(&r, sc->size);
                    if (!src || sc->size > 16384) { fail = "disk interface state: truncated disk"; sc->data = NULL; t->nsec = (int)i; break; }
                    sc->data = (uint8_t *)malloc(sc->size ? sc->size : 1);
                    if (!sc->data) { fail = "out of memory"; t->nsec = (int)i; break; }
                    memcpy(sc->data, src, sc->size);
                }
            }
    }

    if (!fail) {
        n->cmd = (uint8_t)zxr_u8(&r); n->track = (uint8_t)zxr_u8(&r); n->sector = (uint8_t)zxr_u8(&r);
        n->data = (uint8_t)zxr_u8(&r); n->st = (uint8_t)zxr_u8(&r);
        n->drq = zxr_i32(&r); n->intrq = zxr_i32(&r); n->busy = zxr_i32(&r);
        n->type1 = zxr_i32(&r); n->hld = zxr_i32(&r); n->dir = zxr_i32(&r);
        n->int_cond = zxr_i32(&r); n->state = zxr_i32(&r);
        n->evt = zxr_u64(&r); n->now = zxr_u64(&r); n->clock = zxr_u64(&r);
        n->steps = zxr_i32(&r); n->fin_bits = (uint8_t)zxr_u8(&r);
        int xd = zxr_i32(&r), xc = zxr_i32(&r), xsd = zxr_i32(&r), xx = zxr_i32(&r);
        n->xi = zxr_i32(&r); n->xn = zxr_i32(&r);
        n->idstart = zxr_u64(&r); n->tbase = zxr_u64(&r);
        zxr_bytes(&r, n->rabuf, sizeof n->rabuf);
        n->slot = zxr_i32(&r); n->wt_first = (uint8_t)zxr_u8(&r); n->wt_crc = (uint16_t)zxr_u16(&r); n->wt_prev_f5 = zxr_i32(&r);
        zxr_bytes(&r, n->trkbuf, sizeof n->trkbuf);
        zxr_bytes(&r, n->wtb, sizeof n->wtb);
        zxr_bytes(&r, n->wtf, sizeof n->wtf);
        if (r.bad) fail = "disk interface state: truncated";
        else if (n->state < S_IDLE || n->state > S_WT_END) fail = "disk interface state: bad FDC state";
        else if (xd >= 0) {
            if (xd > 3 || !n->disk[xd] || xc < 0 || xc >= MAX_CYL || xsd < 0 || xsd > 1 || xx < 0 ||
                xx >= n->disk[xd]->trk[xc][xsd].nsec) fail = "disk interface state: bad sector reference";
            else n->xs = &n->disk[xd]->trk[xc][xsd].sec[xx];
        } else n->xs = NULL;
        if (!fail && (n->xi < 0 || n->xn < 0 || n->slot < 0 || n->slot > (int)TRACK_BYTES + 3 ||
                      n->xi > (int)TRACK_BYTES + 3 || n->xn > 16384)) fail = "disk interface state: bad transfer position";
    }

    if (fail) {
        for (int d = 0; d < 4; d++) zb_disk_free(n->disk[d]);
        free(n);
        seterr(err, errlen, fail);
        return 0;
    }
    /* Commit: drop the old disks, take over the new structure. The sector
     * pointer xs refers to heap memory that does not move. */
    for (int d = 0; d < 4; d++) zb_disk_free(b->disk[d]);
    *b = *n;
    free(n);
    return 1;
}
