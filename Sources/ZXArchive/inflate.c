/* inflate.c - minimal zlib/inflate decoder (puff-style): TZX CSW Z-RLE blocks and ZIP entries. */
#include "zxinflate.h"
#include <stdlib.h>
#include <string.h>

static uint32_t rd16(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }

#define MAXBITS 15
#define MAXLCODES 286
#define MAXDCODES 30
#define FIXLCODES 288
#define MAX_OUT (256u * 1024u * 1024u)

typedef struct {
    const uint8_t *in;
    size_t inlen, pos;
    uint32_t bitbuf;
    int bitcnt;
    uint8_t *out;
    size_t outlen, outcap;
    int err;
} Inf;

typedef struct { short count[MAXBITS + 1]; short symbol[FIXLCODES]; } Huff;

static int getbits(Inf *s, int need)
{
    uint32_t val = s->bitbuf;
    while (s->bitcnt < need) {
        if (s->pos >= s->inlen) { s->err = 1; return 0; }
        val |= (uint32_t)s->in[s->pos++] << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = val >> need;
    s->bitcnt -= need;
    return (int)(val & ((1u << need) - 1));
}

static int put(Inf *s, uint8_t b)
{
    if (s->outlen == s->outcap) {
        size_t nc = s->outcap ? s->outcap * 2 : 65536;
        if (nc > MAX_OUT) { s->err = 1; return 0; }
        uint8_t *n = (uint8_t *)realloc(s->out, nc);
        if (!n) { s->err = 1; return 0; }
        s->out = n;
        s->outcap = nc;
    }
    s->out[s->outlen++] = b;
    return 1;
}

static int decode(Inf *s, const Huff *h)
{
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= MAXBITS; len++) {
        code |= getbits(s, 1);
        if (s->err) return -1;
        int count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

static int construct(Huff *h, const short *length, int n)
{
    short offs[MAXBITS + 1];
    for (int l = 0; l <= MAXBITS; l++) h->count[l] = 0;
    for (int i = 0; i < n; i++) h->count[length[i]]++;
    if (h->count[0] == n) return 0;
    int left = 1;
    for (int l = 1; l <= MAXBITS; l++) {
        left <<= 1;
        left -= h->count[l];
        if (left < 0) return left;
    }
    offs[1] = 0;
    for (int l = 1; l < MAXBITS; l++) offs[l + 1] = (short)(offs[l] + h->count[l]);
    for (int i = 0; i < n; i++)
        if (length[i] != 0) h->symbol[offs[length[i]]++] = (short)i;
    return left;
}

static int codes(Inf *s, const Huff *lc, const Huff *dc)
{
    static const short lens[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
    static const short lext[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
    static const short dists[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
    static const short dext[30] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
    for (;;) {
        int sym = decode(s, lc);
        if (sym < 0 || s->err) return -1;
        if (sym < 256) {
            if (!put(s, (uint8_t)sym)) return -1;
        } else if (sym == 256) {
            return 0;
        } else {
            sym -= 257;
            if (sym >= 29) return -1;
            int len = lens[sym] + getbits(s, lext[sym]);
            int ds = decode(s, dc);
            if (ds < 0 || ds >= 30 || s->err) return -1;
            size_t dist = (size_t)dists[ds] + (size_t)getbits(s, dext[ds]);
            if (s->err || dist > s->outlen) return -1;
            while (len--) if (!put(s, s->out[s->outlen - dist])) return -1;
        }
    }
}

static int fixed(Inf *s)
{
    static int built = 0;
    static Huff lencode, distcode;
    if (!built) {
        short lengths[FIXLCODES];
        int sym;
        for (sym = 0; sym < 144; sym++) lengths[sym] = 8;
        for (; sym < 256; sym++) lengths[sym] = 9;
        for (; sym < 280; sym++) lengths[sym] = 7;
        for (; sym < FIXLCODES; sym++) lengths[sym] = 8;
        construct(&lencode, lengths, FIXLCODES);
        for (sym = 0; sym < MAXDCODES; sym++) lengths[sym] = 5;
        construct(&distcode, lengths, MAXDCODES);
        built = 1;
    }
    return codes(s, &lencode, &distcode);
}

static int dynamic(Inf *s)
{
    static const short order[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
    short lengths[MAXLCODES + MAXDCODES];
    Huff lencode, distcode;
    int nlen = getbits(s, 5) + 257;
    int ndist = getbits(s, 5) + 1;
    int ncode = getbits(s, 4) + 4;
    if (s->err || nlen > MAXLCODES || ndist > MAXDCODES) return -1;
    int idx;
    for (idx = 0; idx < ncode; idx++) lengths[order[idx]] = (short)getbits(s, 3);
    for (; idx < 19; idx++) lengths[order[idx]] = 0;
    if (s->err) return -1;
    if (construct(&lencode, lengths, 19) != 0) return -1;
    idx = 0;
    while (idx < nlen + ndist) {
        int sym = decode(s, &lencode);
        if (sym < 0 || s->err) return -1;
        if (sym < 16) lengths[idx++] = (short)sym;
        else {
            int len = 0, rep;
            if (sym == 16) {
                if (idx == 0) return -1;
                len = lengths[idx - 1];
                rep = 3 + getbits(s, 2);
            } else if (sym == 17) rep = 3 + getbits(s, 3);
            else rep = 11 + getbits(s, 7);
            if (idx + rep > nlen + ndist) return -1;
            while (rep--) lengths[idx++] = (short)len;
        }
    }
    if (lengths[256] == 0) return -1;
    int err = construct(&lencode, lengths, nlen);
    if (err && (err < 0 || nlen != lencode.count[0] + lencode.count[1])) return -1;
    err = construct(&distcode, lengths + nlen, ndist);
    if (err && (err < 0 || ndist != distcode.count[0] + distcode.count[1])) return -1;
    return codes(s, &lencode, &distcode);
}

/* Inflates a raw deflate stream starting at `s->in`. Returns 0 on success. */
static int inflate_blocks(Inf *s)
{
    int last;
    do {
        last = getbits(s, 1);
        int type = getbits(s, 2);
        int r;
        if (s->err) { r = -1; }
        else if (type == 0) {
            s->bitbuf = 0; s->bitcnt = 0;
            if (s->pos + 4 > s->inlen) { r = -1; }
            else {
                uint32_t len = rd16(s->in + s->pos);
                uint32_t nlen = rd16(s->in + s->pos + 2);
                s->pos += 4;
                if ((len ^ 0xFFFF) != nlen || s->pos + len > s->inlen) r = -1;
                else {
                    r = 0;
                    for (uint32_t i = 0; i < len; i++) if (!put(s, s->in[s->pos++])) { r = -1; break; }
                }
            }
        }
        else if (type == 1) r = fixed(s);
        else if (type == 2) r = dynamic(s);
        else r = -1;
        if (r != 0) return -1;
    } while (!last);
    return 0;
}

/* Decompresses a raw deflate stream (as stored in ZIP files). Returns a
 * malloc'd buffer or NULL. */
uint8_t *zx_inflate_raw(const uint8_t *src, size_t srclen, size_t *outlen)
{
    Inf s;
    memset(&s, 0, sizeof s);
    s.in = src;
    s.inlen = srclen;
    if (inflate_blocks(&s) != 0) { free(s.out); return NULL; }
    if (!s.out) { s.out = (uint8_t *)malloc(1); if (!s.out) return NULL; }
    *outlen = s.outlen;
    return s.out;
}

/* Decompresses a zlib stream. Returns a malloc'd buffer or NULL. */
uint8_t *zx_inflate_zlib(const uint8_t *src, size_t srclen, size_t *outlen)
{
    if (srclen < 2 || (src[0] & 0x0F) != 8) return NULL;
    return zx_inflate_raw(src + 2, srclen - 2, outlen);
}
