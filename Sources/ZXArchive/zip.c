/* zip.c - minimal ZIP reader (stored + deflate) that picks the best wanted
 * file inside an archive. */
#include "zxarchive.h"
#include "zxinflate.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void set_err(char *err, size_t el, const char *msg) { if (err && el) snprintf(err, el, "%s", msg); }

static uint32_t le16(const uint8_t *p) { return p[0] | (p[1] << 8); }
static uint32_t le32(const uint8_t *p) { return p[0] | (p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

/* Earlier extensions in the list rank higher. 0 = not wanted. */
static int rank_for(const char *name, const char *const *exts, int n_exts)
{
    const char *dot = strrchr(name, '.');
    if (!dot) return 0;
    for (int i = 0; i < n_exts; i++) {
        const char *a = dot + 1, *b = exts[i];
        while (*a && *b && tolower((unsigned char)*a) == *b) { a++; b++; }
        if (!*a && !*b) return n_exts - i;
    }
    return 0;
}

uint8_t *zx_zip_extract(const uint8_t *z, size_t n, const char *const *exts, int n_exts,
                        char *name_out, size_t name_cap, char *err, size_t el, size_t *out_len)
{
    if (n < 22) { set_err(err, el, "Not a valid ZIP archive"); return NULL; }
    size_t eocd = SIZE_MAX;
    size_t lo = n > 22 + 65535 ? n - 22 - 65535 : 0;
    for (size_t i = n - 22 + 1; i-- > lo;)
        if (le32(z + i) == 0x06054b50) { eocd = i; break; }
    if (eocd == SIZE_MAX) { set_err(err, el, "Not a valid ZIP archive"); return NULL; }
    uint32_t count = le16(z + eocd + 10), cdsize = le32(z + eocd + 12), cdoff = le32(z + eocd + 16);
    if ((uint64_t)cdoff + cdsize > n) { set_err(err, el, "Corrupt ZIP directory"); return NULL; }

    size_t best_pos = 0; int best_rank = 0; char best_name[256] = "";
    uint32_t best_method = 0, best_csize = 0, best_usize = 0, best_lho = 0;
    size_t p = cdoff;
    for (uint32_t i = 0; i < count; i++) {
        if (p + 46 > n || le32(z + p) != 0x02014b50) break;
        uint32_t method = le16(z + p + 10), csize = le32(z + p + 20), usize = le32(z + p + 24);
        uint32_t nlen = le16(z + p + 28), xlen = le16(z + p + 30), clen = le16(z + p + 32), lho = le32(z + p + 42);
        if (p + 46 + nlen > n) break;
        char name[256];
        size_t cn = nlen < sizeof name - 1 ? nlen : sizeof name - 1;
        memcpy(name, z + p + 46, cn); name[cn] = 0;
        int r = rank_for(name, exts, n_exts);
        if (r > best_rank && !(name[nlen ? nlen - 1 : 0] == '/') && (method == 0 || method == 8)) {
            best_rank = r; best_pos = p; (void)best_pos;
            memcpy(best_name, name, sizeof best_name);
            best_method = method; best_csize = csize; best_usize = usize; best_lho = lho;
        }
        p += 46 + nlen + xlen + clen;
    }
    if (!best_rank) { set_err(err, el, "No supported file inside the ZIP"); return NULL; }
    if ((uint64_t)best_lho + 30 > n || le32(z + best_lho) != 0x04034b50) { set_err(err, el, "Corrupt ZIP entry"); return NULL; }
    size_t dstart = (size_t)best_lho + 30 + le16(z + best_lho + 26) + le16(z + best_lho + 28);
    if ((uint64_t)dstart + best_csize > n) { set_err(err, el, "Truncated ZIP entry"); return NULL; }
    const char *base = strrchr(best_name, '/');
    base = base ? base + 1 : best_name;
    if (name_out && name_cap) { strncpy(name_out, base, name_cap - 1); name_out[name_cap - 1] = 0; }

    uint8_t *res;
    if (best_method == 0) {
        res = (uint8_t *)malloc(best_csize ? best_csize : 1);
        if (!res) return NULL;
        memcpy(res, z + dstart, best_csize);
        *out_len = best_csize;
    } else {
        res = zx_inflate_raw(z + dstart, best_csize, out_len);
        if (!res) { set_err(err, el, "Could not decompress the ZIP entry"); return NULL; }
        if (best_usize && *out_len != best_usize) { free(res); set_err(err, el, "ZIP entry has the wrong size"); return NULL; }
    }
    return res;
}
