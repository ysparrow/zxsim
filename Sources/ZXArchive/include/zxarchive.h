/* zxarchive.h - minimal ZIP reader shared by the machines and the front ends.
 * CONTRACT HEADER. Inflate itself is in zxinflate.h. */
#ifndef ZXARCHIVE_H
#define ZXARCHIVE_H
#include <stddef.h>
#include <stdint.h>
#include "zxinflate.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Extracts the best wanted entry of a ZIP. `exts` lists lower-case extensions
 * without the dot, best first; matching ignores case. Stored and deflated
 * entries only. Returns malloc'd data (free with free()) and its base name in
 * name_out, or NULL with a message in err. */
uint8_t *zx_zip_extract(const uint8_t *zip, size_t zlen, const char *const *exts, int n_exts,
                        char *name_out, size_t name_cap, char *err, size_t errlen, size_t *out_len);
#ifdef __cplusplus
}
#endif
#endif
