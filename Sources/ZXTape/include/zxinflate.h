/* zxinflate.h - tiny inflate decoder shared by the tape (TZX CSW) and the
 * machine's ZIP reader. Returned buffers are malloc'd (free with free()). */
#ifndef ZXINFLATE_H
#define ZXINFLATE_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Raw deflate stream (ZIP method 8). Returns NULL on error. */
uint8_t *zx_inflate_raw(const uint8_t *src, size_t srclen, size_t *outlen);
/* zlib-wrapped stream. Returns NULL on error. */
uint8_t *zx_inflate_zlib(const uint8_t *src, size_t srclen, size_t *outlen);
#ifdef __cplusplus
}
#endif
#endif
