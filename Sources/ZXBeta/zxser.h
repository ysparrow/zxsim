/* zxser.h - tiny little-endian serialiser used by the state save/load code.
 * Private to the module; Sources/ZXBeta/zxser.h and Sources/ZXMachine/zxser.h
 * are identical copies (each target is compiled on its own). */
#ifndef ZXSER_H
#define ZXSER_H

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint8_t *p; size_t n, cap; int oom; } ZXW;

static inline void zxw_init(ZXW *w) { w->p = NULL; w->n = w->cap = 0; w->oom = 0; }
static inline void zxw_free(ZXW *w) { free(w->p); w->p = NULL; w->n = w->cap = 0; }
static inline uint8_t *zxw_grow(ZXW *w, size_t k)
{
    if (w->oom) return NULL;
    if (w->n + k > w->cap) {
        size_t nc = w->cap ? w->cap : 256;
        while (nc < w->n + k) nc *= 2;
        uint8_t *np = (uint8_t *)realloc(w->p, nc);
        if (!np) { w->oom = 1; return NULL; }
        w->p = np; w->cap = nc;
    }
    uint8_t *r = w->p + w->n;
    w->n += k;
    return r;
}
static inline void zxw_bytes(ZXW *w, const void *d, size_t k)
{
    uint8_t *r = zxw_grow(w, k);
    if (r && k) memcpy(r, d, k);
}
static inline void zxw_u8(ZXW *w, uint32_t v) { uint8_t *r = zxw_grow(w, 1); if (r) r[0] = (uint8_t)v; }
static inline void zxw_u16(ZXW *w, uint32_t v)
{
    uint8_t *r = zxw_grow(w, 2);
    if (r) { r[0] = (uint8_t)v; r[1] = (uint8_t)(v >> 8); }
}
static inline void zxw_u32(ZXW *w, uint32_t v)
{
    uint8_t *r = zxw_grow(w, 4);
    if (r) for (int i = 0; i < 4; i++) r[i] = (uint8_t)(v >> (8 * i));
}
static inline void zxw_u64(ZXW *w, uint64_t v)
{
    uint8_t *r = zxw_grow(w, 8);
    if (r) for (int i = 0; i < 8; i++) r[i] = (uint8_t)(v >> (8 * i));
}
static inline void zxw_f32(ZXW *w, float f) { uint32_t u; memcpy(&u, &f, 4); zxw_u32(w, u); }
static inline void zxw_f64(ZXW *w, double f) { uint64_t u; memcpy(&u, &f, 8); zxw_u64(w, u); }

/* Reader: any overrun sets `bad`, after which every read returns 0. */
typedef struct { const uint8_t *p; size_t n, pos; int bad; } ZXR;

static inline void zxr_init(ZXR *r, const uint8_t *p, size_t n) { r->p = p; r->n = n; r->pos = 0; r->bad = 0; }
static inline const uint8_t *zxr_take(ZXR *r, size_t k)
{
    if (r->bad || k > r->n - r->pos) { r->bad = 1; return NULL; }
    const uint8_t *q = r->p + r->pos;
    r->pos += k;
    return q;
}
static inline uint32_t zxr_u8(ZXR *r) { const uint8_t *q = zxr_take(r, 1); return q ? q[0] : 0; }
static inline uint32_t zxr_u16(ZXR *r) { const uint8_t *q = zxr_take(r, 2); return q ? (uint32_t)(q[0] | (q[1] << 8)) : 0; }
static inline uint32_t zxr_u32(ZXR *r)
{
    const uint8_t *q = zxr_take(r, 4);
    return q ? (uint32_t)q[0] | ((uint32_t)q[1] << 8) | ((uint32_t)q[2] << 16) | ((uint32_t)q[3] << 24) : 0;
}
static inline uint64_t zxr_u64(ZXR *r) { uint64_t lo = zxr_u32(r); uint64_t hi = zxr_u32(r); return lo | (hi << 32); }
static inline float zxr_f32(ZXR *r) { uint32_t u = zxr_u32(r); float f; memcpy(&f, &u, 4); return f; }
static inline double zxr_f64(ZXR *r) { uint64_t u = zxr_u64(r); double f; memcpy(&f, &u, 8); return f; }
static inline int32_t zxr_i32(ZXR *r) { return (int32_t)zxr_u32(r); }
static inline int zxr_bytes(ZXR *r, void *dst, size_t k)
{
    const uint8_t *q = zxr_take(r, k);
    if (!q) return 0;
    memcpy(dst, q, k);
    return 1;
}

#endif
