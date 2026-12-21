/* beta_internal.h - private structures shared by the ZXBeta C files. */
#ifndef BETA_INTERNAL_H
#define BETA_INTERNAL_H

#include "zxbeta.h"
#include <stdint.h>
#include <stddef.h>

#define TRACK_BYTES 6250u        /* MFM DD: 200 ms / 32 us */
#define BYTE_T      112u         /* 32 us at 3.5 MHz */
#define REV_T       700000ull    /* 300 rpm */
#define INDEX_PULSE_T 7000ull    /* index pulse width, 2 ms */
#define MAX_CYL     86
#define MAX_SEC     32
#define MS_T        3500ull

enum { SF_DELETED = 1, SF_IDCRC = 2, SF_DATACRC = 4, SF_NODATA = 8 };

typedef struct {
    uint8_t  c, h, r, n, flags;
    uint16_t pos;    /* byte position of the first A1 of the ID address mark */
    uint16_t dpos;   /* byte position of the first data byte */
    uint16_t size;   /* data bytes (128 << n) */
    uint8_t *data;   /* malloc'ed, size bytes */
} Sector;

typedef struct {
    int    nsec;
    Sector sec[MAX_SEC];
    uint8_t dirty;
} Track;

typedef struct {
    int ncyl, nsides;
    int dirty;
    Track trk[MAX_CYL][2];
} Disk;

/* disk.c */
uint16_t zb_crc16(uint16_t crc, const uint8_t *p, size_t n);
Disk *zb_disk_new(int ncyl, int nsides);
void  zb_disk_free(Disk *d);
void  zb_track_clear(Track *t);
void  zb_track_format_std(Track *t, int cyl, int interleave, const uint8_t *src);
Disk *zb_disk_from_trd(const uint8_t *d, size_t len, int interleave, char *err, size_t errlen);
Disk *zb_disk_from_scl(const uint8_t *d, size_t len, int interleave, char *err, size_t errlen);
size_t zb_disk_export_trd(const Disk *d, uint8_t *out, size_t cap);
void  zb_track_build_raw(const Track *t, uint8_t *buf);
void  zb_track_parse_stream(Track *t, const uint8_t *b, const uint8_t *flags, unsigned n);

/* FDC states */
enum {
    S_IDLE, S_IDXWAIT,
    S_T1_STEP, S_T1_AFTER, S_T1_VERIFY,
    S_FINISH,
    S_T2_SEARCH, S_T2_ID, S_RD_BYTE, S_RD_END, S_WR_BYTE, S_WR_END,
    S_RA_SEARCH, S_RA_BYTE,
    S_RT_START, S_RT_BYTE,
    S_WT_START, S_WT_FIRST, S_WT_BYTE, S_WT_END
};

struct ZXBeta {
    Disk   *disk[4];
    int     wp[4];
    int     phys[4];       /* physical cylinder of each drive's head */
    int     interleave;

    /* system register */
    uint8_t sys;
    int     drv, side, hlt, in_reset;

    /* WD1793 */
    uint8_t cmd, track, sector, data;
    uint8_t st;            /* latched status bits (command dependent) */
    int     drq, intrq, busy, type1, hld, dir;
    int     int_cond;      /* force-interrupt condition bits I0..I3 */
    int     state;
    uint64_t evt, now, clock;
    int     steps;
    uint8_t fin_bits;

    /* transfer */
    Sector *xs;
    int     xi, xn;
    uint64_t idstart, tbase;
    uint8_t  rabuf[6];
    int      slot;
    uint8_t  wt_first;
    uint16_t wt_crc;
    int      wt_prev_f5;
    uint8_t  trkbuf[TRACK_BYTES];
    uint8_t  wtb[TRACK_BYTES + 4];
    uint8_t  wtf[TRACK_BYTES + 4];
};

/* fdc.c */
void zb_fdc_reset(ZXBeta *b);
void zb_fdc_run(ZXBeta *b, uint64_t t);
uint8_t zb_fdc_read(ZXBeta *b, int reg, uint64_t t);
void zb_fdc_write(ZXBeta *b, int reg, uint8_t v, uint64_t t);
void zb_fdc_abort(ZXBeta *b);
void zb_fdc_sysreg(ZXBeta *b, uint8_t v, uint64_t t);

#endif
