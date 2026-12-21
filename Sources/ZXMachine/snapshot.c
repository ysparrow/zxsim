/* snapshot.c - .sna (48K) and .z80 (v1/v2/v3, 48K hardware) load, .z80 v3 save. */
#include "machine_internal.h"

#define QFRAME 17472   /* T-states per quarter frame */

void zxm_set_err(char *err, size_t el, const char *msg)
{
    if (err && el) { strncpy(err, msg, el - 1); err[el - 1] = 0; }
}

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

/* Common tail of a snapshot load: place the beam at `tstates`. */
static void apply_common(ZXMachine *m, uint32_t tstates, uint8_t border)
{
    Z80 *c = &m->cpu;
    if (tstates >= ZX_TSTATES_PER_FRAME) tstates = 0;
    m->frame_base += c->tstates;      /* keep the absolute clock monotonic */
    c->tstates = tstates;
    c->halted = 0; c->ei_delay = 0; c->q = 0; c->nmi_pending = 0; c->int_line = 0;
    c->data_bus = 0xFF;
    m->trdos_paged = 0;
    m->border = border & 7;
    m->last_fe = m->border;
    zx_video_seek(m, tstates);
    /* The frame so far is shown with the new border / memory contents. */
    m->cur_level = zx_machine_compute_level(m);
    zx_audio_reset(m, zx_machine_abs(m));
    m->tape_last = zx_machine_abs(m);
}

/* ------------------------------------------------------------------ SNA */
int zx_snapshot_load_sna(ZXMachine *m, const uint8_t *d, size_t n, char *err, size_t el)
{
    if (n == 27 + 131072 + 4 || n == 27 + 2 * 131072 + 4 || n > 49179 + 16) {
        zxm_set_err(err, el, "128K .sna snapshots are not supported (48K only)");
        return 0;
    }
    if (n != 49179) { zxm_set_err(err, el, "Not a 48K .sna snapshot (wrong size)"); return 0; }
    Z80 *c = &m->cpu;
    c->i = d[0];
    c->hl_ = rd16(d + 1); c->de_ = rd16(d + 3); c->bc_ = rd16(d + 5); c->af_ = rd16(d + 7);
    c->hl = rd16(d + 9); c->de = rd16(d + 11); c->bc = rd16(d + 13);
    c->iy = rd16(d + 15); c->ix = rd16(d + 17);
    c->iff1 = c->iff2 = (d[19] >> 2) & 1;
    c->r = d[20];
    c->af = rd16(d + 21);
    c->sp = rd16(d + 23);
    c->im = d[25] & 3; if (c->im > 2) c->im = 1;
    memcpy(m->ram, d + 27, 49152);
    uint8_t lo = zx_machine_peek(m, c->sp), hi = zx_machine_peek(m, (uint16_t)(c->sp + 1));
    c->pc = (uint16_t)(lo | (hi << 8));
    c->sp += 2;
    c->wz = c->pc;
    apply_common(m, 0, d[26]);
    return 1;
}

/* ------------------------------------------------------------------ Z80 */
/* Decompresses ED ED nn bb. Returns bytes consumed, or -1 on error. */
static long z80_unpack(const uint8_t *src, size_t srclen, uint8_t *dst, size_t dstlen, int v1)
{
    size_t i = 0, o = 0;
    while (o < dstlen) {
        if (v1 && i + 4 <= srclen && src[i] == 0 && src[i + 1] == 0xED && src[i + 2] == 0xED && src[i + 3] == 0) {
            break;   /* end marker */
        }
        if (i >= srclen) return -1;
        if (src[i] == 0xED && i + 1 < srclen && src[i + 1] == 0xED) {
            if (i + 4 > srclen) return -1;
            unsigned cnt = src[i + 2]; uint8_t b = src[i + 3];
            if (o + cnt > dstlen) return -1;
            memset(dst + o, b, cnt); o += cnt; i += 4;
        } else {
            dst[o++] = src[i++];
        }
    }
    if (o != dstlen) return -1;
    return (long)i;
}

int zx_snapshot_load_z80(ZXMachine *m, const uint8_t *d, size_t n, char *err, size_t el)
{
    if (n < 30) { zxm_set_err(err, el, "Not a .z80 snapshot (too short)"); return 0; }
    uint8_t b12 = d[12] == 255 ? 1 : d[12];
    int version = 1;
    size_t hdr = 30;
    uint16_t pc = rd16(d + 6);
    uint32_t tstates = 0;
    if (pc == 0) {
        if (n < 32) { zxm_set_err(err, el, "Truncated .z80 header"); return 0; }
        unsigned xl = rd16(d + 30);
        if (xl == 23) version = 2; else if (xl == 54 || xl == 55) version = 3;
        else { zxm_set_err(err, el, "Unknown .z80 version"); return 0; }
        hdr = 32 + xl;
        if (n < hdr) { zxm_set_err(err, el, "Truncated .z80 header"); return 0; }
        unsigned hw = d[34];
        int ok = version == 2 ? (hw == 0 || hw == 1) : (hw == 0 || hw == 1 || hw == 3);
        if (!ok) {
            zxm_set_err(err, el, "Only 48K .z80 snapshots are supported (this one is for a 128K, +3, SamRam or other machine)");
            return 0;
        }
        pc = rd16(d + 32);
        if (version == 3 && xl >= 26) {
            unsigned lo = rd16(d + 55), hi = d[57];
            if (lo <= QFRAME - 1) tstates = (((hi + 1) & 3)) * QFRAME + (QFRAME - 1 - lo);
        }
    }

    uint8_t ram[49152];
    memset(ram, 0, sizeof ram);
    if (version == 1) {
        if (b12 & 0x20) {
            if (z80_unpack(d + 30, n - 30, ram, 49152, 1) < 0) { zxm_set_err(err, el, "Corrupt compressed .z80 data"); return 0; }
        } else {
            if (n - 30 < 49152) { zxm_set_err(err, el, "Truncated .z80 snapshot"); return 0; }
            memcpy(ram, d + 30, 49152);
        }
    } else {
        size_t p = hdr;
        int got = 0;
        while (p + 3 <= n) {
            unsigned len = rd16(d + p), page = d[p + 2];
            p += 3;
            int unc = len == 0xFFFF;
            size_t clen = unc ? 16384 : len;
            if (p + clen > n) { zxm_set_err(err, el, "Truncated .z80 snapshot"); return 0; }
            uint8_t *dst = NULL;
            if (page == 8) dst = ram; else if (page == 4) dst = ram + 16384; else if (page == 5) dst = ram + 32768;
            if (dst) {
                if (unc) memcpy(dst, d + p, 16384);
                else if (z80_unpack(d + p, clen, dst, 16384, 0) < 0) { zxm_set_err(err, el, "Corrupt compressed .z80 page"); return 0; }
                got++;
            }
            p += clen;
        }
        if (got < 3) { zxm_set_err(err, el, "The .z80 snapshot lacks some RAM pages"); return 0; }
    }

    Z80 *c = &m->cpu;
    c->af = (uint16_t)((d[0] << 8) | d[1]);
    c->bc = (uint16_t)((d[3] << 8) | d[2]);
    c->hl = (uint16_t)((d[5] << 8) | d[4]);
    c->pc = pc;
    c->sp = rd16(d + 8);
    c->i = d[10];
    c->r = (uint8_t)((d[11] & 0x7F) | ((b12 & 1) << 7));
    c->de = (uint16_t)((d[14] << 8) | d[13]);
    c->bc_ = (uint16_t)((d[16] << 8) | d[15]);
    c->de_ = (uint16_t)((d[18] << 8) | d[17]);
    c->hl_ = (uint16_t)((d[20] << 8) | d[19]);
    c->af_ = (uint16_t)((d[21] << 8) | d[22]);
    c->iy = rd16(d + 23);
    c->ix = rd16(d + 25);
    c->iff1 = d[27] ? 1 : 0;
    c->iff2 = d[28] ? 1 : 0;
    c->im = d[29] & 3; if (c->im > 2) c->im = 1;
    c->wz = pc;
    memcpy(m->ram, ram, sizeof ram);
    apply_common(m, tstates, (b12 >> 1) & 7);
    return 1;
}

/* ----------------------------------------------------------- Z80 saving */
static size_t z80_pack(const uint8_t *src, size_t n, uint8_t *dst)
{
    size_t i = 0, o = 0;
    while (i < n) {
        size_t run = 1;
        while (i + run < n && src[i + run] == src[i] && run < 255) run++;
        if (run >= 5 || (src[i] == 0xED && run >= 2)) {
            dst[o++] = 0xED; dst[o++] = 0xED; dst[o++] = (uint8_t)run; dst[o++] = src[i];
            i += run;
        } else if (src[i] == 0xED && i + 1 < n) {
            dst[o++] = 0xED; dst[o++] = src[i + 1];   /* a lone ED takes its successor literally */
            i += 2;
        } else {
            dst[o++] = src[i++];
        }
    }
    return o;
}

size_t zx_machine_save_z80(ZXMachine *m, uint8_t *out, size_t cap)
{
    const Z80 *c = &m->cpu;
    uint8_t hdr[86];
    memset(hdr, 0, sizeof hdr);
    hdr[0] = (uint8_t)(c->af >> 8); hdr[1] = (uint8_t)c->af;
    hdr[2] = (uint8_t)c->bc; hdr[3] = (uint8_t)(c->bc >> 8);
    hdr[4] = (uint8_t)c->hl; hdr[5] = (uint8_t)(c->hl >> 8);
    wr16(hdr + 8, c->sp);
    hdr[10] = c->i; hdr[11] = c->r & 0x7F;
    hdr[12] = (uint8_t)(((c->r >> 7) & 1) | (m->border << 1));
    hdr[13] = (uint8_t)c->de; hdr[14] = (uint8_t)(c->de >> 8);
    hdr[15] = (uint8_t)c->bc_; hdr[16] = (uint8_t)(c->bc_ >> 8);
    hdr[17] = (uint8_t)c->de_; hdr[18] = (uint8_t)(c->de_ >> 8);
    hdr[19] = (uint8_t)c->hl_; hdr[20] = (uint8_t)(c->hl_ >> 8);
    hdr[21] = (uint8_t)(c->af_ >> 8); hdr[22] = (uint8_t)c->af_;
    wr16(hdr + 23, c->iy); wr16(hdr + 25, c->ix);
    hdr[27] = c->iff1; hdr[28] = c->iff2; hdr[29] = c->im & 3;
    wr16(hdr + 30, 54);
    wr16(hdr + 32, c->pc);
    hdr[34] = 0;                         /* 48K */
    uint32_t t = c->tstates % ZX_TSTATES_PER_FRAME;
    unsigned q = t / QFRAME;
    wr16(hdr + 55, (uint16_t)(QFRAME - 1 - (t % QFRAME)));
    hdr[57] = (uint8_t)((q + 3) & 3);

    size_t total = sizeof hdr;
    uint8_t *packed = (uint8_t *)malloc(16384 * 2 + 16);
    uint8_t pages[3] = { 8, 4, 5 };
    size_t plen[3];
    uint8_t *pbuf[3];
    for (int i = 0; i < 3; i++) {
        pbuf[i] = (uint8_t *)malloc(16384 * 2 + 16);
        size_t pl = z80_pack(m->ram + i * 16384, 16384, pbuf[i]);
        if (pl >= 16384) { memcpy(pbuf[i], m->ram + i * 16384, 16384); pl = 16384; plen[i] = 0xFFFF; }
        else plen[i] = pl;
        total += 3 + pl;
        (void)pages;
    }
    free(packed);
    if (out && cap >= total) {
        memcpy(out, hdr, sizeof hdr);
        size_t o = sizeof hdr;
        for (int i = 0; i < 3; i++) {
            size_t pl = plen[i] == 0xFFFF ? 16384 : plen[i];
            wr16(out + o, (uint16_t)plen[i]); out[o + 2] = pages[i]; o += 3;
            memcpy(out + o, pbuf[i], pl); o += pl;
        }
    }
    for (int i = 0; i < 3; i++) free(pbuf[i]);
    return total;
}
