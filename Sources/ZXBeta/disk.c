/* disk.c - disk model (tracks of sectors), TRD/SCL import, TRD export,
 * raw track synthesis and write-track stream parsing. */
#include "beta_internal.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static uint16_t crc_tab[256];
static int crc_ready;

static void crc_init(void)
{
    for (int i = 0; i < 256; i++) {
        uint16_t c = (uint16_t)(i << 8);
        for (int k = 0; k < 8; k++) c = (c & 0x8000) ? (uint16_t)((c << 1) ^ 0x1021) : (uint16_t)(c << 1);
        crc_tab[i] = c;
    }
    crc_ready = 1;
}

uint16_t zb_crc16(uint16_t crc, const uint8_t *p, size_t n)
{
    if (!crc_ready) crc_init();
    while (n--) crc = (uint16_t)((crc << 8) ^ crc_tab[(crc >> 8) ^ *p++]);
    return crc;
}

static void seterr(char *err, size_t n, const char *msg)
{
    if (err && n) snprintf(err, n, "%s", msg);
}

Disk *zb_disk_new(int ncyl, int nsides)
{
    Disk *d = calloc(1, sizeof(Disk));
    if (!d) return NULL;
    d->ncyl = ncyl;
    d->nsides = nsides;
    return d;
}

void zb_track_clear(Track *t)
{
    for (int i = 0; i < t->nsec; i++) { free(t->sec[i].data); t->sec[i].data = NULL; }
    t->nsec = 0;
}

void zb_disk_free(Disk *d)
{
    if (!d) return;
    for (int c = 0; c < MAX_CYL; c++)
        for (int s = 0; s < 2; s++) zb_track_clear(&d->trk[c][s]);
    free(d);
}

/* TR-DOS standard track: 16 x 256-byte sectors, ID side byte 0, gaps as
 * written by the TR-DOS formatter (see PLAN / fdc.c for byte timing). */
void zb_track_format_std(Track *t, int cyl, int interleave, const uint8_t *src)
{
    int order[16];
    zb_track_clear(t);
    for (int i = 0; i < 16; i++) order[i] = -1;
    if (interleave < 1) interleave = 1;
    int slot = 0;
    for (int r = 0; r < 16; r++) {
        while (order[slot] >= 0) slot = (slot + 1) % 16;
        order[slot] = r;
        slot = (slot + interleave) % 16;
    }
    for (int k = 0; k < 16; k++) {
        Sector *s = &t->sec[k];
        int r = order[k];
        s->c = (uint8_t)cyl; s->h = 0; s->r = (uint8_t)(r + 1); s->n = 1; s->flags = 0;
        s->size = 256;
        s->pos = (uint16_t)(146 + k * 372 + 12);
        s->dpos = (uint16_t)(s->pos + 48);
        s->data = calloc(1, 256);
        if (s->data && src) memcpy(s->data, src + r * 256, 256);
    }
    t->nsec = 16;
}

static void geometry_from_image(const uint8_t *d, size_t len, int *ncyl, int *nsides)
{
    int sides = 2, decl = 0;
    if (len >= 0x8E4) {
        uint8_t ty = d[0x8E3];                 /* disk type byte of the info sector */
        if ((ty == 0x18 || ty == 0x19) && len <= 327680) sides = 1;
        /* Many images are cut after the last used track; the disk they came
         * from had the full geometry declared here (the rest is blank). */
        if (ty == 0x16) { sides = 2; decl = 80; }
        else if (ty == 0x17) { sides = 2; decl = 40; }
        else if (ty == 0x18) { sides = 1; decl = 80; }
        else if (ty == 0x19) { sides = 1; decl = 40; }
    }
    size_t per = 4096u * (size_t)sides;
    size_t cyl = (len + per - 1) / per;
    if (cyl < (size_t)decl) cyl = (size_t)decl;
    if (cyl < 1) cyl = 1;
    if (cyl > MAX_CYL) cyl = MAX_CYL;
    *ncyl = (int)cyl;
    *nsides = sides;
}

Disk *zb_disk_from_trd(const uint8_t *d, size_t len, int interleave, char *err, size_t errlen)
{
    if (len < 4096) { seterr(err, errlen, "TRD image too small"); return NULL; }
    int ncyl, nsides;
    geometry_from_image(d, len, &ncyl, &nsides);
    Disk *disk = zb_disk_new(ncyl, nsides);
    if (!disk) { seterr(err, errlen, "out of memory"); return NULL; }
    uint8_t zero[4096];
    memset(zero, 0, sizeof zero);
    for (int c = 0; c < ncyl; c++) {
        for (int s = 0; s < nsides; s++) {
            size_t lt = (nsides == 2) ? (size_t)(c * 2 + s) : (size_t)c;
            size_t off = lt * 4096;
            const uint8_t *src;
            uint8_t tmp[4096];
            if (off + 4096 <= len) src = d + off;
            else {
                memcpy(tmp, zero, sizeof tmp);
                if (off < len) memcpy(tmp, d + off, len - off);
                src = tmp;
            }
            zb_track_format_std(&disk->trk[c][s], c, interleave, src);
            if (!disk->trk[c][s].sec[0].data) { zb_disk_free(disk); seterr(err, errlen, "out of memory"); return NULL; }
        }
    }
    return disk;
}

Disk *zb_disk_from_scl(const uint8_t *d, size_t len, int interleave, char *err, size_t errlen)
{
    if (len < 9 || memcmp(d, "SINCLAIR", 8) != 0) { seterr(err, errlen, "not an SCL file"); return NULL; }
    unsigned cnt = d[8];
    size_t doff = 9 + (size_t)cnt * 14;
    if (doff > len) { seterr(err, errlen, "SCL header truncated"); return NULL; }
    if (cnt > 128) { seterr(err, errlen, "SCL has more than 128 files"); return NULL; }
    unsigned total = 0;
    for (unsigned i = 0; i < cnt; i++) total += d[9 + i * 14 + 13];
    if (total > 2544) { seterr(err, errlen, "SCL data does not fit on a disk"); return NULL; }
    if (doff + (size_t)total * 256 > len) { seterr(err, errlen, "SCL data truncated"); return NULL; }

    uint8_t *img = calloc(1, 655360);
    if (!img) { seterr(err, errlen, "out of memory"); return NULL; }
    unsigned ls = 16;  /* first free logical sector */
    for (unsigned i = 0; i < cnt; i++) {
        const uint8_t *h = d + 9 + i * 14;
        uint8_t *e = img + i * 16;
        memcpy(e, h, 14);
        e[14] = (uint8_t)(ls % 16);
        e[15] = (uint8_t)(ls / 16);
        ls += h[13];
    }
    memcpy(img + 4096, d + doff, (size_t)total * 256);
    uint8_t *info = img + 0x800;
    info[0xE1] = (uint8_t)(ls % 16);
    info[0xE2] = (uint8_t)(ls / 16);
    info[0xE3] = 0x16;
    info[0xE4] = (uint8_t)cnt;
    unsigned fr = 2560 - ls;
    info[0xE5] = (uint8_t)(fr & 0xFF);
    info[0xE6] = (uint8_t)(fr >> 8);
    info[0xE7] = 0x10;
    memset(info + 0xEA, ' ', 9);
    memset(info + 0xF5, ' ', 8);

    char warn[96] = "";
    size_t end = doff + (size_t)total * 256;
    if (len >= end + 4) {
        uint32_t sum = 0;
        for (size_t i = 0; i < end; i++) sum += d[i];
        uint32_t st = (uint32_t)d[end] | (uint32_t)d[end + 1] << 8 | (uint32_t)d[end + 2] << 16 | (uint32_t)d[end + 3] << 24;
        if (st != sum) snprintf(warn, sizeof warn, "warning: SCL checksum mismatch");
    }
    Disk *disk = zb_disk_from_trd(img, 655360, interleave, err, errlen);
    free(img);
    if (disk && warn[0]) seterr(err, errlen, warn);
    return disk;
}

size_t zb_disk_export_trd(const Disk *d, uint8_t *out, size_t cap)
{
    size_t total = (size_t)d->ncyl * (size_t)d->nsides * 4096;
    if (!out || cap < total) return total;
    memset(out, 0, total);
    for (int c = 0; c < d->ncyl; c++) {
        for (int s = 0; s < d->nsides; s++) {
            size_t lt = (d->nsides == 2) ? (size_t)(c * 2 + s) : (size_t)c;
            const Track *t = &d->trk[c][s];
            for (int i = 0; i < t->nsec; i++) {
                const Sector *sc = &t->sec[i];
                if (sc->r >= 1 && sc->r <= 16 && sc->size == 256 && sc->data && !(sc->flags & SF_NODATA))
                    memcpy(out + lt * 4096 + (size_t)(sc->r - 1) * 256, sc->data, 256);
            }
        }
    }
    return total;
}

/* ---- raw track synthesis (for Read Track) ------------------------------ */

static void put(uint8_t *buf, long i, uint8_t v)
{
    i %= (long)TRACK_BYTES;
    if (i < 0) i += TRACK_BYTES;
    buf[i] = v;
}

void zb_track_build_raw(const Track *t, uint8_t *buf)
{
    memset(buf, 0x4E, TRACK_BYTES);
    for (int i = 80; i < 92; i++) buf[i] = 0;
    buf[92] = buf[93] = buf[94] = 0xC2; buf[95] = 0xFC;
    for (int i = 0; i < t->nsec; i++) {
        const Sector *s = &t->sec[i];
        long p = s->pos;
        for (int k = 1; k <= 12; k++) put(buf, p - k, 0);
        uint8_t id[8] = { 0xA1, 0xA1, 0xA1, 0xFE, s->c, s->h, s->r, s->n };
        for (int k = 0; k < 8; k++) put(buf, p + k, id[k]);
        uint16_t crc = zb_crc16(0xFFFF, id, 8);
        if (s->flags & SF_IDCRC) crc ^= 0xFFFF;
        put(buf, p + 8, crc >> 8); put(buf, p + 9, crc & 0xFF);
        if (s->flags & SF_NODATA) continue;
        long dp = s->dpos;
        for (int k = 5; k <= 16; k++) put(buf, dp - k, 0);
        uint8_t mark = (s->flags & SF_DELETED) ? 0xF8 : 0xFB;
        put(buf, dp - 4, 0xA1); put(buf, dp - 3, 0xA1); put(buf, dp - 2, 0xA1); put(buf, dp - 1, mark);
        uint8_t hd[4] = { 0xA1, 0xA1, 0xA1, mark };
        crc = zb_crc16(0xFFFF, hd, 4);
        crc = zb_crc16(crc, s->data, s->size);
        if (s->flags & SF_DATACRC) crc ^= 0xFFFF;
        for (unsigned k = 0; k < s->size; k++) put(buf, dp + k, s->data[k]);
        put(buf, dp + s->size, crc >> 8); put(buf, dp + s->size + 1, crc & 0xFF);
    }
}

/* ---- write-track stream parsing ---------------------------------------- */

void zb_track_parse_stream(Track *t, const uint8_t *b, const uint8_t *f, unsigned n)
{
    zb_track_clear(t);
    Sector *pending = NULL;
    unsigned i = 0;
    while (i < n) {
        if (!(f[i] & 1)) { i++; continue; }
        unsigned first = i, j = i;
        while (j < n && (f[j] & 1)) j++;
        unsigned run = j - first;
        if (j >= n) break;
        uint8_t mark = b[j];
        uint8_t hd[4] = { 0xA1, 0xA1, 0xA1, mark };
        if (mark == 0xFE) {
            if (j + 6 >= n || t->nsec >= MAX_SEC) { i = j + 1; continue; }
            uint8_t id[8] = { 0xA1, 0xA1, 0xA1, 0xFE, b[j + 1], b[j + 2], b[j + 3], b[j + 4] };
            uint16_t crc = zb_crc16(0xFFFF, id, 8);
            uint16_t got = (uint16_t)((b[j + 5] << 8) | b[j + 6]);
            Sector *s = &t->sec[t->nsec];
            memset(s, 0, sizeof *s);
            s->c = b[j + 1]; s->h = b[j + 2]; s->r = b[j + 3]; s->n = b[j + 4];
            s->size = (uint16_t)(128u << (s->n & 3));
            s->data = calloc(1, s->size);
            if (!s->data) { i = j + 1; continue; }
            s->flags = SF_NODATA | (crc != got ? SF_IDCRC : 0);
            s->pos = (uint16_t)(run >= 3 ? j - 3 : first);
            s->dpos = (uint16_t)(j + 7);
            t->nsec++;
            pending = s;
            i = j + 7;
        } else if (mark >= 0xF8 && mark <= 0xFB) {
            if (!pending) { i = j + 1; continue; }
            Sector *s = pending;
            pending = NULL;
            unsigned ds = j + 1;
            unsigned avail = ds < n ? n - ds : 0;
            unsigned ncopy = avail < s->size ? avail : s->size;
            memcpy(s->data, b + ds, ncopy);
            uint16_t crc = zb_crc16(0xFFFF, hd, 4);
            crc = zb_crc16(crc, s->data, s->size);
            int bad = 1;
            if (ds + s->size + 1 < n) {
                uint16_t got = (uint16_t)((b[ds + s->size] << 8) | b[ds + s->size + 1]);
                bad = (got != crc);
            }
            s->flags = (uint8_t)((s->flags & SF_IDCRC) | (bad ? SF_DATACRC : 0) | (mark != 0xFB ? SF_DELETED : 0));
            s->dpos = (uint16_t)ds;
            i = ds + s->size + 2;
        } else {
            i = j + 1;
        }
    }
}
