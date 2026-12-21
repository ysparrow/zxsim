/*
 * zxbeta.h - Beta 128 disk interface: WD1793 FDC + 4 drives, TRD/SCL images.
 * CONTRACT HEADER: the machine depends on it.
 *
 * Paging of the TR-DOS ROM is the machine's job (M1 fetch at 0x3D00-0x3DFF
 * while the 48K ROM is mapped pages TR-DOS in; M1 fetch at >= 0x4000 pages
 * it out). The interface's ports respond only while TR-DOS is paged in.
 * Ports (low byte): 0x1F cmd/status, 0x3F track, 0x5F sector, 0x7F data,
 * 0xFF system register (write: drive select/side/reset/density; read:
 * bit7 INTRQ, bit6 DRQ).
 * `tstate` is a monotonic 64-bit T-state clock (3.5 MHz) used for FDC
 * timing (rotation 300 rpm = 700000 T/rev, index pulses, step rates).
 */
#ifndef ZXBETA_H
#define ZXBETA_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ZXBeta ZXBeta;

ZXBeta *zx_beta_create(void);
void    zx_beta_free(ZXBeta *b);
void    zx_beta_reset(ZXBeta *b);

/* Insert an image into drive 0..3. Format from content/extension hint
 * ("trd", "scl"); SCL is converted to an in-memory TRD. Returns 1 on success. */
int  zx_beta_insert(ZXBeta *b, int drive, const uint8_t *data, size_t len,
                    const char *filename_hint, char *err, size_t errlen);
void zx_beta_eject(ZXBeta *b, int drive);
int  zx_beta_has_disk(const ZXBeta *b, int drive);
int  zx_beta_is_dirty(const ZXBeta *b, int drive);
/* Copy the drive's image as TRD into out. Returns bytes needed (call with
 * out=NULL to query size). */
size_t zx_beta_export_trd(const ZXBeta *b, int drive, uint8_t *out, size_t cap);

int     zx_beta_handles_port(uint16_t port);
uint8_t zx_beta_in(ZXBeta *b, uint16_t port, uint64_t tstate);
void    zx_beta_out(ZXBeta *b, uint16_t port, uint8_t value, uint64_t tstate);

/* For a drive activity LED: returns 1 if the motor/head is busy. */
int  zx_beta_activity(const ZXBeta *b, int *drive);

#ifdef __cplusplus
}
#endif
#endif
