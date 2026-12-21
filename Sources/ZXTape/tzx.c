/* tzx.c - TAP / TZX container parsing and block descriptions. */
#include "zxtape_internal.h"

void zx_set_err(char *err, size_t errlen, const char *msg)
{
    if (err && errlen) snprintf(err, errlen, "%s", msg);
}

ZXBlock *zx_add_block(ZXTape *t, uint16_t id, uint32_t off, uint32_t len)
{
    if (t->nblocks == t->cap) {
        int ncap = t->cap ? t->cap * 2 : 64;
        ZXBlock *nb = (ZXBlock *)realloc(t->blocks, (size_t)ncap * sizeof(ZXBlock));
        if (!nb) return NULL;
        t->blocks = nb;
        t->cap = ncap;
    }
    ZXBlock *b = &t->blocks[t->nblocks++];
    b->id = id;
    b->off = off;
    b->len = len;
    b->desc[0] = 0;
    return b;
}

/* Copies printable text, replacing everything else by '?'. */
static void text_copy(char *dst, size_t dstsize, const uint8_t *p, size_t n)
{
    size_t i = 0;
    for (; i < n && i + 1 < dstsize; i++) {
        uint8_t c = p[i];
        dst[i] = (c >= 32 && c < 127) ? (char)c : '?';
    }
    dst[i] = 0;
}

/* Describes a standard ROM header block (flag 0, 17 bytes of header data).
 * Returns 1 and fills `out` if `p` looks like a header. */
static int describe_header(char *out, size_t outsize, const uint8_t *p, uint32_t n)
{
    if (n != 19 || p[0] != 0 || p[1] > 3) return 0;
    static const char *const kinds[4] = { "Program", "Number array", "Character array", "Bytes" };
    char name[16];
    text_copy(name, sizeof name, p + 2, 10);
    size_t l = strlen(name);
    while (l && name[l - 1] == ' ') name[--l] = 0;
    snprintf(out, outsize, "%s: %s", kinds[p[1]], name);
    return 1;
}

static void describe_std(char *out, size_t outsize, const char *prefix, const uint8_t *p, uint32_t n)
{
    char tmp[64];
    if (describe_header(tmp, sizeof tmp, p, n))
        snprintf(out, outsize, "%s%s", prefix, tmp);
    else
        snprintf(out, outsize, "%sdata %u bytes", prefix, n >= 2 ? n - 2 : n);
}

int zx_parse_tap(ZXTape *t, char *err, size_t errlen)
{
    size_t pos = 0;
    int idx = 0;
    while (pos + 2 <= t->len) {
        uint32_t l = rd16(t->data + pos);
        if (pos + 2 + l > t->len) l = (uint32_t)(t->len - pos - 2); /* truncated */
        ZXBlock *b = zx_add_block(t, ID_TAP, (uint32_t)pos + 2, l);
        if (!b) { zx_set_err(err, errlen, "out of memory"); return 0; }
        char tmp[80];
        describe_std(tmp, sizeof tmp, "", t->data + pos + 2, l);
        if (tmp[0] >= 'a' && tmp[0] <= 'z') tmp[0] = (char)(tmp[0] - 32);
        snprintf(b->desc, sizeof b->desc, "%s", tmp);
        pos += 2 + l;
        idx++;
    }
    if (idx == 0) { zx_set_err(err, errlen, "TAP file contains no blocks"); return 0; }
    return 1;
}

/* Block layout table. Returns 0 if the header does not fit.
 * Sets *body_off (relative to the id byte + 1) and *body_len. */
static int tzx_layout(const uint8_t *p, size_t rem, uint8_t id, uint32_t *skip, uint64_t *body)
{
    /* p points just after the id byte; rem = bytes available after it */
    *skip = 0;
    #define NEED(n) do { if (rem < (size_t)(n)) return 0; } while (0)
    switch (id) {
    case 0x10: NEED(4);  *body = 4  + (uint64_t)rd16(p + 2); return 1;
    case 0x11: NEED(18); *body = 18 + (uint64_t)rd24(p + 15); return 1;
    case 0x12: *body = 4; return 1;
    case 0x13: NEED(1);  *body = 1 + 2u * p[0]; return 1;
    case 0x14: NEED(10); *body = 10 + (uint64_t)rd24(p + 7); return 1;
    case 0x15: NEED(8);  *body = 8  + (uint64_t)rd24(p + 5); return 1;
    case 0x20: *body = 2; return 1;
    case 0x21: NEED(1);  *body = 1 + p[0]; return 1;
    case 0x22: *body = 0; return 1;
    case 0x23: *body = 2; return 1;
    case 0x24: *body = 2; return 1;
    case 0x25: *body = 0; return 1;
    case 0x26: NEED(1);  *body = 1 + 2u * p[0]; return 1;
    case 0x27: *body = 0; return 1;
    case 0x28: NEED(2);  *body = 2 + (uint64_t)rd16(p); return 1;
    case 0x30: NEED(1);  *body = 1 + p[0]; return 1;
    case 0x31: NEED(2);  *body = 2 + p[1]; return 1;
    case 0x32: NEED(2);  *body = 2 + (uint64_t)rd16(p); return 1;
    case 0x33: NEED(1);  *body = 1 + 3u * p[0]; return 1;
    case 0x34: *body = 8; return 1;
    case 0x35: NEED(14); *body = 14 + (uint64_t)rd32(p + 10); return 1;
    case 0x40: NEED(4);  *body = 4 + (uint64_t)rd24(p + 1); return 1;
    case 0x5A: *body = 9; return 1;
    default:   /* 0x18, 0x19, 0x2A, 0x2B and all unknown blocks: DWORD length */
        NEED(4);
        *skip = 4;
        *body = rd32(p);
        return 1;
    }
    #undef NEED
}

static void describe_tzx(ZXTape *t, ZXBlock *b)
{
    const uint8_t *p = t->data + b->off;
    uint32_t n = b->len;
    char *d = b->desc;
    size_t ds = sizeof b->desc;
    char tmp[64];
    switch (b->id) {
    case 0x10: describe_std(d, ds, "Standard: ", p + 4, n >= 4 ? (rd16(p + 2) < n - 4 ? rd16(p + 2) : n - 4) : 0); break;
    case 0x11: {
        uint32_t l = n >= 18 ? rd24(p + 15) : 0;
        if (n >= 18 && l > n - 18) l = n - 18;
        if (n >= 18 && describe_header(tmp, sizeof tmp, p + 18, l))
            snprintf(d, ds, "Turbo: %s", tmp);
        else
            snprintf(d, ds, "Turbo data %u bytes", l);
        break; }
    case 0x12: snprintf(d, ds, "Pure tone: %u x %u T", n >= 4 ? rd16(p + 2) : 0, n >= 2 ? rd16(p) : 0); break;
    case 0x13: snprintf(d, ds, "Pulse sequence: %u pulses", n ? p[0] : 0); break;
    case 0x14: {
        uint32_t l = n >= 10 ? rd24(p + 7) : 0;
        if (n >= 10 && l > n - 10) l = n - 10;
        snprintf(d, ds, "Pure data %u bytes", l); break; }
    case 0x15: {
        uint32_t l = n >= 8 ? rd24(p + 5) : 0;
        if (n >= 8 && l > n - 8) l = n - 8;
        snprintf(d, ds, "Direct recording %u bytes", l); break; }
    case 0x18: snprintf(d, ds, "CSW recording: %u pulses at %u Hz", n >= 10 ? rd32(p + 6) : 0, n >= 6 ? rd24(p + 2) : 0); break;
    case 0x19: snprintf(d, ds, "Generalized data: %u symbols", n >= 14 ? rd32(p + 8) : 0); break;
    case 0x20: {
        uint32_t ms = n >= 2 ? rd16(p) : 0;
        if (ms) snprintf(d, ds, "Pause %u ms", ms); else snprintf(d, ds, "Stop the tape");
        break; }
    case 0x21: text_copy(tmp, sizeof tmp, p + 1, n ? (p[0] < n - 1 ? p[0] : n - 1) : 0);
               snprintf(d, ds, "Group: %s", tmp); break;
    case 0x22: snprintf(d, ds, "Group end"); break;
    case 0x23: snprintf(d, ds, "Jump %d", n >= 2 ? (int)(int16_t)rd16(p) : 0); break;
    case 0x24: snprintf(d, ds, "Loop start x%u", n >= 2 ? rd16(p) : 0); break;
    case 0x25: snprintf(d, ds, "Loop end"); break;
    case 0x26: snprintf(d, ds, "Call sequence (%u calls)", n ? p[0] : 0); break;
    case 0x27: snprintf(d, ds, "Return from sequence"); break;
    case 0x28: snprintf(d, ds, "Select block"); break;
    case 0x2A: snprintf(d, ds, "Stop the tape if in 48K mode"); break;
    case 0x2B: snprintf(d, ds, "Set signal level %u", n ? p[0] : 0); break;
    case 0x30: text_copy(tmp, sizeof tmp, p + 1, n ? (p[0] < n - 1 ? p[0] : n - 1) : 0);
               snprintf(d, ds, "Text: %s", tmp); break;
    case 0x31: text_copy(tmp, sizeof tmp, p + 2, n >= 2 ? (p[1] < n - 2 ? p[1] : n - 2) : 0);
               snprintf(d, ds, "Message: %s", tmp); break;
    case 0x32: {
        /* archive info: look for the title entry (id 0) */
        tmp[0] = 0;
        if (n >= 3) {
            uint32_t cnt = p[2], o = 3;
            for (uint32_t i = 0; i < cnt && o + 2 <= n; i++) {
                uint32_t l = p[o + 1];
                if (o + 2 + l > n) break;
                if (p[o] == 0) { text_copy(tmp, sizeof tmp, p + o + 2, l); break; }
                o += 2 + l;
            }
        }
        if (tmp[0]) snprintf(d, ds, "Archive info: %s", tmp); else snprintf(d, ds, "Archive info");
        break; }
    case 0x33: snprintf(d, ds, "Hardware type"); break;
    case 0x34: snprintf(d, ds, "Emulation info"); break;
    case 0x35: {
        text_copy(tmp, sizeof tmp, p, n >= 10 ? 10 : n);
        size_t l = strlen(tmp);
        while (l && tmp[l - 1] == ' ') tmp[--l] = 0;
        snprintf(d, ds, "Custom info: %s", tmp);
        break; }
    case 0x40: snprintf(d, ds, "Snapshot"); break;
    case 0x5A: snprintf(d, ds, "Glue block"); break;
    case ID_BAD: snprintf(d, ds, "Truncated block"); break;
    default:   snprintf(d, ds, "Unknown block 0x%02X (skipped)", b->id & 0xFF); break;
    }
}

int zx_parse_tzx(ZXTape *t, char *err, size_t errlen)
{
    if (t->len < 10 || memcmp(t->data, "ZXTape!\x1a", 8) != 0) {
        zx_set_err(err, errlen, "not a TZX file (bad signature)");
        return 0;
    }
    size_t pos = 10;
    while (pos < t->len) {
        uint8_t id = t->data[pos];
        const uint8_t *p = t->data + pos + 1;
        size_t rem = t->len - pos - 1;
        uint32_t skip;
        uint64_t body;
        if (!tzx_layout(p, rem, id, &skip, &body)) {
            /* header does not fit: treat as truncated tail */
            ZXBlock *b = zx_add_block(t, ID_BAD, (uint32_t)(pos + 1), (uint32_t)rem);
            if (!b) { zx_set_err(err, errlen, "out of memory"); return 0; }
            describe_tzx(t, b);
            break;
        }
        uint16_t bid = id;
        size_t avail = rem - skip;
        int truncated = 0;
        if (body > avail) {
            body = avail;
            truncated = 1;
        }
        ZXBlock *b = zx_add_block(t, bid, (uint32_t)(pos + 1 + skip), (uint32_t)body);
        if (!b) { zx_set_err(err, errlen, "out of memory"); return 0; }
        describe_tzx(t, b);
        if (truncated) break;
        pos += 1 + skip + body;
    }
    return 1;
}
