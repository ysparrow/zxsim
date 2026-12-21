/*
 * tape_rec.c - recording to tape (SAVE).
 *
 * Two paths feed the machine's "recorded tape" (a ZXTapeWriter):
 *
 *  1. The SA-BYTES trap (fast save). At 0x04C2 the CPU holds A = flag,
 *     IX = start, DE = length. The block is built from memory, appended, and the
 *     CPU is moved to the routine's epilogue (0x053F) with the registers the ROM
 *     would leave, so the ROM itself restores the border, enables interrupts and
 *     checks BREAK, then returns to the caller.
 *
 *  2. Edge recording. Every write to port 0xFE tells us the MIC level (bit 3).
 *     While capturing, each level change is an edge; the T-state differences
 *     between edges are the pulse durations. A gap of 300 ms or more closes the
 *     block. The pulses go to zx_tapew_append_recording(), which recognises ROM
 *     timing and stores a standard data block, or keeps exact pulses otherwise.
 *     The last pulse of a recording has no closing edge, so it is not measured.
 *
 * The pause stored after a block is the silence before the next block's first
 * edge. A block is closed (and counted) at the end of the frame in which the
 * silence reaches 300 ms, before the next block is known, so it gets a
 * provisional 1 s pause that is corrected when the next block starts.
 */
#include "machine_internal.h"

#define SILENCE_T        (300u * 3500u)     /* 300 ms */
#define DEFAULT_PAUSE_MS 1000u
#define AUTO_PAUSE_MAX_MS 5000u             /* longer silences between ROM SAVEs are not tape time */
#define MIN_PULSES       16u                /* shorter bursts are noise, not blocks */
#define MAX_PULSES       (8u * 1024 * 1024) /* a block this long is closed by force */

void zx_rec_init(ZXMachine *m)
{
    m->rec.fast_save = 1;
    m->rec.auto_record = 1;
}

void zx_rec_free(ZXMachine *m)
{
    zx_tapew_free(m->rec.w);
    free(m->rec.pulses);
    memset(&m->rec, 0, sizeof m->rec);
}

static ZXTapeWriter *writer(ZXMachine *m)
{
    if (!m->rec.w) m->rec.w = zx_tapew_create();
    return m->rec.w;
}

/* Closes the open block (if any) with the given pause. */
static void close_block(ZXMachine *m, uint32_t pause_ms, int provisional)
{
    ZXRec *r = &m->rec;
    if (!r->open) return;
    r->open = 0;
    if (r->npulses >= MIN_PULSES && writer(m)) {
        if (zx_tapew_append_recording(r->w, r->pulses, r->npulses, pause_ms)) {
            r->unsaved++;
            r->patch_pending = provisional;
            r->patch_edge = r->last_edge;
            r->patch_auto = !r->manual;
        }
    }
    r->npulses = 0;
    if (!r->manual) r->capturing = 0;       /* an automatic capture covers one ROM SAVE block */
}

static void start_block(ZXMachine *m, uint64_t t)
{
    ZXRec *r = &m->rec;
    if (r->patch_pending) {                  /* now the pause after the previous block is known */
        uint64_t ms = (t - r->patch_edge) / 3500u;
        if (r->patch_auto && ms > AUTO_PAUSE_MAX_MS) ms = DEFAULT_PAUSE_MS;   /* a later, unrelated SAVE */
        zx_tapew_set_last_pause(r->w, ms > 0xFFFF ? 0xFFFF : (uint32_t)ms);
        r->patch_pending = 0;
    }
    r->open = 1;
    r->npulses = 0;
    r->last_edge = t;
}

static void edge(ZXMachine *m, uint64_t t)
{
    ZXRec *r = &m->rec;
    if (!r->open) { start_block(m, t); return; }
    uint64_t gap = t - r->last_edge;
    if (gap >= SILENCE_T) {
        uint64_t ms = gap / 3500u;
        close_block(m, ms > 0xFFFF ? 0xFFFF : (uint32_t)ms, 0);
        if (m->rec.capturing) start_block(m, t);
        return;
    }
    if (r->npulses == r->cap) {
        size_t nc = r->cap ? r->cap * 2 : 4096;
        uint32_t *np = (uint32_t *)realloc(r->pulses, nc * sizeof *np);
        if (!np) return;
        r->pulses = np; r->cap = nc;
    }
    r->pulses[r->npulses++] = (uint32_t)gap;
    r->last_edge = t;
    if (r->npulses >= MAX_PULSES) close_block(m, DEFAULT_PAUSE_MS, 0);
}

void zx_rec_out(ZXMachine *m, uint64_t abs_t, uint8_t v)
{
    ZXRec *r = &m->rec;
    int level = (v >> 3) & 1;
    if (level == r->mic) return;
    r->mic = level;
    if (r->capturing) edge(m, abs_t);
}

void zx_rec_end_frame(ZXMachine *m, uint64_t abs_end)
{
    ZXRec *r = &m->rec;
    if (r->open && abs_end > r->last_edge && abs_end - r->last_edge >= SILENCE_T) close_block(m, DEFAULT_PAUSE_MS, 1);
}

/* The CPU is at the epilogue of SA-BYTES. An automatic capture ends here: whatever
 * the program does to the MIC bit afterwards (key clicks, the next SAVE) is not part of the block. */
void zx_rec_sa_end(ZXMachine *m)
{
    ZXRec *r = &m->rec;
    close_block(m, DEFAULT_PAUSE_MS, 1);
    if (!r->manual) r->capturing = 0;
}

void zx_rec_reset(ZXMachine *m)
{
    ZXRec *r = &m->rec;
    close_block(m, DEFAULT_PAUSE_MS, 0);
    r->patch_pending = 0;
    r->mic = 0;                          /* the reset ULA drives MIC low */
    if (!r->manual) r->capturing = 0;
}

/* ---- the SA-BYTES trap ------------------------------------------------------ */

int zx_rec_sa_bytes(ZXMachine *m)
{
    ZXRec *r = &m->rec;
    Z80 *c = &m->cpu;
    if (!r->fast_save) {
        /* real-time SAVE: start collecting edges for this block */
        if (r->auto_record && !r->capturing) r->capturing = 1;
        return 0;
    }
    uint16_t ix = c->ix, de = c->de;
    uint8_t flag = (uint8_t)(c->af >> 8), parity = flag;
    size_t n = (size_t)de + 2;
    uint8_t *buf = (uint8_t *)malloc(n);
    if (!buf || !writer(m)) { free(buf); return 0; }
    buf[0] = flag;
    for (uint32_t i = 0; i < de; i++) {
        uint8_t b = zx_machine_peek(m, (uint16_t)(ix + i));
        buf[1 + i] = b;
        parity ^= b;
    }
    buf[n - 1] = parity;
    close_block(m, DEFAULT_PAUSE_MS, 0);          /* keep the order of blocks */
    r->patch_pending = 0;
    int ok = zx_tapew_append_data(r->w, buf, n, DEFAULT_PAUSE_MS);
    free(buf);
    if (!ok) return 0;
    r->unsaved++;

    /* State at the end of SA-BYTES, just before its RET to 0x053F (measured by
     * running the ROM routine in real time): IX is one past the parity byte, DE
     * wrapped to 0xFFFF, the bit loop leaves B = 0, C = 0x0E, HL = 0 and the
     * alternate AF = 0x0DBA; A = 0 with Z, H and C set. */
    c->ix = (uint16_t)(ix + de + 1);
    c->de = 0xFFFF;
    c->hl = 0x0000;
    c->bc = 0x000E;
    c->af = 0x0051;
    c->af_ = 0x0DBA;
    c->iff1 = c->iff2 = 0;
    c->pc = ZX_ROM_SA_RET;
    c->wz = c->pc;
    return 1;
}

/* ---- public API -------------------------------------------------------------- */

void zx_machine_set_fast_save(ZXMachine *m, int on) { m->rec.fast_save = on != 0; }
void zx_machine_set_auto_record(ZXMachine *m, int on) { m->rec.auto_record = on != 0; }

void zx_machine_tape_record(ZXMachine *m, int on)
{
    ZXRec *r = &m->rec;
    if (on) { r->manual = 1; r->capturing = 1; return; }
    r->manual = 0;
    close_block(m, DEFAULT_PAUSE_MS, 0);
    r->capturing = 0;
}

int zx_machine_tape_recording(const ZXMachine *m)
{
    return m->rec.manual ? 1 : m->rec.capturing ? 2 : 0;
}

int zx_machine_recorded_block_count(const ZXMachine *m) { return zx_tapew_block_count(m->rec.w); }
const char *zx_machine_recorded_block_desc(const ZXMachine *m, int i) { return zx_tapew_block_desc(m->rec.w, i); }
int  zx_machine_recorded_unsaved(const ZXMachine *m) { return m->rec.unsaved; }
void zx_machine_recorded_mark_saved(ZXMachine *m) { m->rec.unsaved = 0; }

size_t zx_machine_export_recorded(ZXMachine *m, ZXTapeFormat fmt, uint8_t *out, size_t cap,
                                  char *err, size_t errlen)
{
    close_block(m, DEFAULT_PAUSE_MS, 0);      /* a block still being captured is complete now */
    if (err && errlen) err[0] = 0;
    if (!m->rec.w) {
        if (err && errlen) snprintf(err, errlen, "There is nothing recorded");
        return 0;
    }
    return zx_tapew_serialize(m->rec.w, fmt, out, cap, err, errlen);
}

void zx_machine_clear_recorded(ZXMachine *m)
{
    ZXRec *r = &m->rec;
    r->open = 0; r->npulses = 0; r->patch_pending = 0; r->unsaved = 0;
    if (!r->manual) r->capturing = 0;
    zx_tapew_clear(r->w);
}

static void put_tape(ZXMachine *m, ZXTape *t)
{
    if (m->tape) zx_tape_free(m->tape);
    m->tape = t;
    m->auto_started = 0;
    m->tape_last = zx_machine_abs(m);
    zx_machine_update_audio_level(m, zx_machine_abs(m));
}

int zx_machine_insert_recorded_tape(ZXMachine *m, char *err, size_t errlen)
{
    close_block(m, DEFAULT_PAUSE_MS, 0);
    ZXTape *t = zx_tapew_to_tape(m->rec.w, err, errlen);
    if (!t) return 0;
    put_tape(m, t);
    return 1;
}

int zx_machine_insert_tape(ZXMachine *m, const uint8_t *data, size_t len, ZXTapeFormat fmt,
                           char *err, size_t errlen)
{
    ZXTape *t = zx_tape_open(data, len, fmt, err, errlen);
    if (!t) return 0;
    put_tape(m, t);
    return 1;
}
