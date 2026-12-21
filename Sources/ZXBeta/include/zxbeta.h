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


/* ---- additions (do not alter the contract above) ---------------------- */

/* Insert an unformatted disk (all tracks empty; TR-DOS FORMAT writes them). */
int  zx_beta_insert_blank(ZXBeta *b, int drive, int cylinders, int sides);
/* Image geometry. Returns 0 if no disk. */
int  zx_beta_geometry(const ZXBeta *b, int drive, int *cylinders, int *sides);
/* Write protect (cleared by insert/eject). */
void zx_beta_set_write_protect(ZXBeta *b, int drive, int wp);
int  zx_beta_get_write_protect(const ZXBeta *b, int drive);
/* Dirty tracking: is_dirty is whole-disk; clear after saving the export. */
void zx_beta_clear_dirty(ZXBeta *b, int drive);
int  zx_beta_track_dirty(const ZXBeta *b, int drive, int cyl, int side);
/* Sector interleave used for images inserted afterwards (1..16, default 2,
 * which gives the TR-DOS order 1,9,2,10,...). */
void zx_beta_set_interleave(ZXBeta *b, int interleave);
/* Advance the FDC to `tstate` without a port access (e.g. once per frame, so
 * zx_beta_activity stays current). */
void zx_beta_sync(ZXBeta *b, uint64_t tstate);
/* NOTE: zx_beta_insert may return 1 with a non-empty `err` containing a
 * warning (e.g. SCL checksum mismatch). */

/* State serialisation (for save states). The blob holds every drive's disk
 * model (including modified sectors and dirty flags), the interface and
 * WD1793 registers and the command state machine with its event times (which
 * are on the machine's monotonic T-state clock). Returns the size needed;
 * writes only if cap is large enough (out may be NULL to query); 0 on failure. */
size_t zx_beta_save_state(const ZXBeta *b, uint8_t *out, size_t cap);
/* Replaces the whole state of `b` (disks included) with a saved one. On error
 * `b` is left unchanged. Returns 1 on success. */
int    zx_beta_load_state(ZXBeta *b, const uint8_t *data, size_t len, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif
