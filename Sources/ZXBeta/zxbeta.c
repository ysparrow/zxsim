/* zxbeta.c - Beta 128 public API: drives, images, port decoding. */
#include "beta_internal.h"
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

/* Portable case-insensitive compare (strcasecmp is not available on MSVC). */
static int zx_strcasecmp(const char *a, const char *b)
{
    while (*a && tolower((unsigned char)*a) == tolower((unsigned char)*b)) { a++; b++; }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

ZXBeta *zx_beta_create(void)
{
    ZXBeta *b = calloc(1, sizeof(ZXBeta));
    if (!b) return NULL;
    b->interleave = 2;
    zx_beta_reset(b);
    return b;
}

void zx_beta_free(ZXBeta *b)
{
    if (!b) return;
    for (int i = 0; i < 4; i++) zb_disk_free(b->disk[i]);
    free(b);
}

/* Power-on / machine reset: the interface returns to drive 0, side 0,
 * FDC idle; disks stay inserted, heads go back to track 0. */
void zx_beta_reset(ZXBeta *b)
{
    zb_fdc_reset(b);
    for (int i = 0; i < 4; i++) b->phys[i] = 0;
    b->sys = 0x3C; b->drv = 0; b->side = 0; b->hlt = 1; b->in_reset = 0;
    b->clock = 0; b->now = 0;
}

static int has_ext(const char *name, const char *ext)
{
    if (!name) return 0;
    size_t n = strlen(name), e = strlen(ext);
    if (n < e) return 0;
    return zx_strcasecmp(name + n - e, ext) == 0;
}

int zx_beta_insert(ZXBeta *b, int drive, const uint8_t *data, size_t len,
                   const char *filename_hint, char *err, size_t errlen)
{
    if (err && errlen) err[0] = 0;
    if (!b || drive < 0 || drive > 3 || !data) {
        if (err && errlen) strncpy(err, "bad arguments", errlen - 1);
        return 0;
    }
    Disk *d;
    if (len >= 8 && memcmp(data, "SINCLAIR", 8) == 0)
        d = zb_disk_from_scl(data, len, b->interleave, err, errlen);
    else if (has_ext(filename_hint, "scl") || (filename_hint && !zx_strcasecmp(filename_hint, "scl")))
        d = zb_disk_from_scl(data, len, b->interleave, err, errlen);
    else
        d = zb_disk_from_trd(data, len, b->interleave, err, errlen);
    if (!d) return 0;
    zx_beta_eject(b, drive);
    b->disk[drive] = d;
    b->wp[drive] = 0;
    return 1;
}

int zx_beta_insert_blank(ZXBeta *b, int drive, int cylinders, int sides)
{
    if (!b || drive < 0 || drive > 3 || cylinders < 1 || cylinders > MAX_CYL || sides < 1 || sides > 2) return 0;
    Disk *d = zb_disk_new(cylinders, sides);
    if (!d) return 0;
    zx_beta_eject(b, drive);
    b->disk[drive] = d;
    b->wp[drive] = 0;
    return 1;
}

void zx_beta_eject(ZXBeta *b, int drive)
{
    if (!b || drive < 0 || drive > 3 || !b->disk[drive]) return;
    if (b->busy && b->drv == drive) {
        zb_fdc_abort(b);
        b->intrq = 1;
    }
    zb_disk_free(b->disk[drive]);
    b->disk[drive] = NULL;
    b->wp[drive] = 0;
}

int zx_beta_has_disk(const ZXBeta *b, int drive)
{
    return b && drive >= 0 && drive < 4 && b->disk[drive] != NULL;
}

int zx_beta_is_dirty(const ZXBeta *b, int drive)
{
    return b && drive >= 0 && drive < 4 && b->disk[drive] && b->disk[drive]->dirty;
}

void zx_beta_clear_dirty(ZXBeta *b, int drive)
{
    if (!b || drive < 0 || drive > 3 || !b->disk[drive]) return;
    Disk *d = b->disk[drive];
    d->dirty = 0;
    for (int c = 0; c < MAX_CYL; c++) { d->trk[c][0].dirty = 0; d->trk[c][1].dirty = 0; }
}

int zx_beta_track_dirty(const ZXBeta *b, int drive, int cyl, int side)
{
    if (!b || drive < 0 || drive > 3 || !b->disk[drive] || cyl < 0 || cyl >= MAX_CYL || side < 0 || side > 1) return 0;
    return b->disk[drive]->trk[cyl][side].dirty;
}

void zx_beta_set_write_protect(ZXBeta *b, int drive, int wp)
{
    if (b && drive >= 0 && drive < 4) b->wp[drive] = wp ? 1 : 0;
}

int zx_beta_get_write_protect(const ZXBeta *b, int drive)
{
    return b && drive >= 0 && drive < 4 && b->wp[drive];
}

void zx_beta_set_interleave(ZXBeta *b, int interleave)
{
    if (b && interleave >= 1 && interleave <= 16) b->interleave = interleave;
}

int zx_beta_geometry(const ZXBeta *b, int drive, int *cylinders, int *sides)
{
    if (!zx_beta_has_disk(b, drive)) return 0;
    if (cylinders) *cylinders = b->disk[drive]->ncyl;
    if (sides) *sides = b->disk[drive]->nsides;
    return 1;
}

size_t zx_beta_export_trd(const ZXBeta *b, int drive, uint8_t *out, size_t cap)
{
    if (!zx_beta_has_disk(b, drive)) return 0;
    return zb_disk_export_trd(b->disk[drive], out, cap);
}

int zx_beta_handles_port(uint16_t port)
{
    uint8_t lo = (uint8_t)port;
    if ((lo & 0x1F) != 0x1F) return 0;
    return lo == 0x1F || lo == 0x3F || lo == 0x5F || lo == 0x7F || lo == 0xFF;
}

void zx_beta_sync(ZXBeta *b, uint64_t tstate)
{
    if (b) zb_fdc_run(b, tstate);
}

uint8_t zx_beta_in(ZXBeta *b, uint16_t port, uint64_t tstate)
{
    switch ((uint8_t)port) {
    case 0x1F: return zb_fdc_read(b, 0, tstate);
    case 0x3F: return zb_fdc_read(b, 1, tstate);
    case 0x5F: return zb_fdc_read(b, 2, tstate);
    case 0x7F: return zb_fdc_read(b, 3, tstate);
    case 0xFF:
        zb_fdc_run(b, tstate);
        return (uint8_t)(0x3F | (b->intrq ? 0x80 : 0) | (b->drq ? 0x40 : 0));
    }
    return 0xFF;
}

void zx_beta_out(ZXBeta *b, uint16_t port, uint8_t value, uint64_t tstate)
{
    switch ((uint8_t)port) {
    case 0x1F: zb_fdc_write(b, 0, value, tstate); break;
    case 0x3F: zb_fdc_write(b, 1, value, tstate); break;
    case 0x5F: zb_fdc_write(b, 2, value, tstate); break;
    case 0x7F: zb_fdc_write(b, 3, value, tstate); break;
    case 0xFF: zb_fdc_sysreg(b, value, tstate); break;
    }
}

int zx_beta_activity(const ZXBeta *b, int *drive)
{
    if (!b) return 0;
    if (drive) *drive = b->drv;
    return b->busy && b->disk[b->drv] != NULL;
}
