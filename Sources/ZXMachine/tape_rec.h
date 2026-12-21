/* tape_rec.h - tape recording (SAVE) state of the machine; private to ZXMachine.
 * See tape_rec.c for the design. */
#ifndef TAPE_REC_H
#define TAPE_REC_H

#include <stddef.h>
#include <stdint.h>
#include "zxtape.h"

#define ZX_ROM_SA_BYTES   0x04C2   /* entry of the ROM SA-BYTES routine: A = flag, IX = start, DE = length */
#define ZX_ROM_SA_RET     0x053F   /* the routine's epilogue (border, BREAK check, EI, RET) */

typedef struct ZXRec {
    ZXTapeWriter *w;          /* the recorded tape (lazily created) */
    int       fast_save;      /* trap SA-BYTES (default 1) */
    int       auto_record;    /* with the trap off, record ROM SAVE in real time automatically (default 1) */
    int       manual;         /* edge recording armed by the user */
    int       capturing;      /* MIC edges are being collected (manual, or automatic for one ROM SAVE) */
    int       mic;            /* last MIC level written to port 0xFE */
    int       open;           /* a block has its first edge */
    uint64_t  last_edge;      /* absolute T-state of the last edge of the open block */
    uint32_t *pulses;         /* durations between edges of the open block */
    size_t    npulses, cap;
    int       patch_pending;  /* the last block was closed by the frame check: its pause is provisional */
    uint64_t  patch_edge;     /* T-state of its last edge */
    int       patch_auto;     /* ... and it was an automatic capture of a ROM SAVE */
    int       unsaved;        /* blocks added since the recorder was last marked saved */
} ZXRec;

struct ZXMachine;
void zx_rec_init(struct ZXMachine *m);
void zx_rec_free(struct ZXMachine *m);
/* A write to port 0xFE (every one, to follow the MIC level). */
void zx_rec_out(struct ZXMachine *m, uint64_t abs_t, uint8_t value);
/* CPU is at SA-BYTES: returns 1 if the call was completed by the trap. */
int  zx_rec_sa_bytes(struct ZXMachine *m);
/* CPU is at the epilogue of SA-BYTES: ends an automatic capture. */
void zx_rec_sa_end(struct ZXMachine *m);
/* End of frame: close a block after a long silence. */
void zx_rec_end_frame(struct ZXMachine *m, uint64_t abs_end);
/* Machine reset: close the open block. */
void zx_rec_reset(struct ZXMachine *m);

#endif
