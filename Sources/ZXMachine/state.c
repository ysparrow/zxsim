/*
 * state.c - ZXSim save states ("ZXST" files, extension .zxstate).
 *
 * A save state restores the machine exactly: the next frame it runs is
 * cycle-for-cycle identical to the one the saved machine would have run. It
 * is taken between frames (the only time the API can be called), which is why
 * the beam position needs no special handling: only the CPU's T-state carry,
 * the ULA latches and the audio synthesiser tail are saved.
 *
 * File layout, all little endian:
 *   "ZXST"  u16 version (1)  u16 reserved (0)
 *   chunks, each:  char id[4], u8 encoding (0 raw, 1 RLE), u8[3] 0,
 *                  u32 stored_len, u32 raw_len, stored bytes
 *   The last chunk is "CRC " (raw, 4 bytes): CRC-32 of every byte before it.
 * Unknown chunks are skipped, so later versions can add chunks. Chunks:
 *   META  descriptive data (title, date, frame count, ROM CRCs, contents)
 *   THMB  optional thumbnail supplied by the app (u32 format, image bytes)
 *   CPU   Z80 registers and flags, T-state in the frame
 *   MACH  machine scalars: absolute clock, frame count, ULA latches, border,
 *         TR-DOS paging, tape position clocks, auto-LOAD script
 *   SETT  emulation settings (fast load, auto tape, issue 2/3 ...)
 *   RAM   48K RAM
 *   ULA   pixel/attribute latches of the beam renderer
 *   FB    the framebuffer as it was after the saved frame
 *   AUDI  beeper synthesiser state (so the sound is continuous too)
 *   TAPE  the tape file bytes and the exact playback position (ZXTape blob)
 *   BETA  Beta 128 interface, WD1793 and all four disks (ZXBeta blob)
 * Keyboard and joystick state are host input and are not saved.
 */
#include "machine_internal.h"
#include "zxser.h"

#define ST_VERSION 1
#define AUDIO_WINDOW 64

/* ------------------------------------------------------------------ CRC */
static uint32_t crc32_update(uint32_t crc, const uint8_t *p, size_t n)
{
    static uint32_t tab[256];
    static int ready;
    if (!ready) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            tab[i] = c;
        }
        ready = 1;
    }
    crc = ~crc;
    while (n--) crc = tab[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

/* ------------------------------------------------------------------ RLE */
/* Control byte c: 0..127 = c+1 literal bytes follow; 128..255 = the next byte
 * repeated c-126 (2..129) times. */
static size_t rle_pack(const uint8_t *src, size_t n, uint8_t *dst)
{
    size_t i = 0, o = 0;
    while (i < n) {
        size_t run = 1;
        while (i + run < n && src[i + run] == src[i] && run < 129) run++;
        if (run >= 3) {
            dst[o++] = (uint8_t)(126 + run); dst[o++] = src[i];
            i += run;
        } else {
            size_t start = i;
            while (i < n && i - start < 128) {
                if (i + 2 < n && src[i] == src[i + 1] && src[i] == src[i + 2]) break;
                i++;
            }
            if (i == start) i++;
            dst[o++] = (uint8_t)(i - start - 1);
            memcpy(dst + o, src + start, i - start);
            o += i - start;
        }
    }
    return o;
}

static int rle_unpack(const uint8_t *src, size_t n, uint8_t *dst, size_t rawlen)
{
    size_t i = 0, o = 0;
    while (i < n) {
        unsigned c = src[i++];
        if (c < 128) {
            size_t k = c + 1;
            if (i + k > n || o + k > rawlen) return 0;
            memcpy(dst + o, src + i, k); i += k; o += k;
        } else {
            size_t k = c - 126;
            if (i >= n || o + k > rawlen) return 0;
            memset(dst + o, src[i++], k); o += k;
        }
    }
    return o == rawlen;
}

/* --------------------------------------------------------------- chunks */
static void put_chunk(ZXW *w, const char *id, const uint8_t *raw, size_t rawlen, int compress)
{
    uint8_t *packed = NULL;
    size_t plen = 0;
    int enc = 0;
    if (compress && rawlen > 64) {
        packed = (uint8_t *)malloc(rawlen + rawlen / 100 + 16);
        if (packed) {
            plen = rle_pack(raw, rawlen, packed);
            if (plen < rawlen) enc = 1;
        }
    }
    zxw_bytes(w, id, 4);
    zxw_u8(w, (uint32_t)enc); zxw_u8(w, 0); zxw_u8(w, 0); zxw_u8(w, 0);
    zxw_u32(w, (uint32_t)(enc ? plen : rawlen));
    zxw_u32(w, (uint32_t)rawlen);
    if (enc) zxw_bytes(w, packed, plen); else zxw_bytes(w, raw, rawlen);
    free(packed);
}

typedef struct {
    char id[4];
    const uint8_t *stored;     /* points into the file */
    uint32_t stored_len, raw_len;
    int enc;
    size_t header_pos;         /* offset of the chunk header */
} Chunk;

#define MAX_CHUNKS 32

/* Splits the file into chunks. Returns the number found, or -1 (error). */
static int split_chunks(const uint8_t *d, size_t n, Chunk *out, int max, uint32_t *version, char *err, size_t el)
{
    if (n < 8 || memcmp(d, "ZXST", 4)) { zxm_set_err(err, el, "Not a ZXSim state file"); return -1; }
    uint32_t ver = (uint32_t)(d[4] | (d[5] << 8));
    if (version) *version = ver;
    if (ver < 1 || ver > ST_VERSION) {
        zxm_set_err(err, el, "This state file was made by a newer version of ZXSim");
        return -1;
    }
    size_t pos = 8;
    int count = 0;
    while (pos < n) {
        if (n - pos < 16) { zxm_set_err(err, el, "Truncated state file"); return -1; }
        if (count >= max) { zxm_set_err(err, el, "Too many chunks in state file"); return -1; }
        Chunk *c = &out[count++];
        memcpy(c->id, d + pos, 4);
        c->enc = d[pos + 4];
        c->stored_len = (uint32_t)(d[pos + 8] | (d[pos + 9] << 8) | (d[pos + 10] << 16) | ((uint32_t)d[pos + 11] << 24));
        c->raw_len = (uint32_t)(d[pos + 12] | (d[pos + 13] << 8) | (d[pos + 14] << 16) | ((uint32_t)d[pos + 15] << 24));
        c->header_pos = pos;
        pos += 16;
        if (c->stored_len > n - pos) { zxm_set_err(err, el, "Truncated state file"); return -1; }
        c->stored = d + pos;
        pos += c->stored_len;
        if (c->enc > 1 || (c->enc == 0 && c->stored_len != c->raw_len)) { zxm_set_err(err, el, "Corrupt state file"); return -1; }
    }
    return count;
}

static const Chunk *find_chunk(const Chunk *cs, int n, const char *id)
{
    for (int i = 0; i < n; i++) if (!memcmp(cs[i].id, id, 4)) return &cs[i];
    return NULL;
}

/* A chunk's raw bytes: *tmp receives a malloc'd buffer when it had to be
 * unpacked (free it); otherwise the returned pointer is into the file. */
static const uint8_t *chunk_data(const Chunk *c, uint8_t **tmp)
{
    *tmp = NULL;
    if (c->enc == 0) return c->stored;
    uint8_t *buf = (uint8_t *)malloc(c->raw_len ? c->raw_len : 1);
    if (!buf) return NULL;
    if (!rle_unpack(c->stored, c->stored_len, buf, c->raw_len)) { free(buf); return NULL; }
    *tmp = buf;
    return buf;
}

/* ----------------------------------------------------------------- save */
#define F_HAS_TAPE   1u
#define F_TRDOS_PAGED 2u

static void put_cpu(ZXW *w, const Z80 *c)
{
    zxw_u16(w, c->af); zxw_u16(w, c->bc); zxw_u16(w, c->de); zxw_u16(w, c->hl);
    zxw_u16(w, c->af_); zxw_u16(w, c->bc_); zxw_u16(w, c->de_); zxw_u16(w, c->hl_);
    zxw_u16(w, c->ix); zxw_u16(w, c->iy); zxw_u16(w, c->sp); zxw_u16(w, c->pc); zxw_u16(w, c->wz);
    zxw_u8(w, c->i); zxw_u8(w, c->r); zxw_u8(w, c->iff1); zxw_u8(w, c->iff2); zxw_u8(w, c->im);
    zxw_u8(w, c->halted); zxw_u8(w, c->q); zxw_u8(w, c->int_line); zxw_u8(w, c->nmi_pending);
    zxw_u8(w, c->ei_delay); zxw_u8(w, c->data_bus); zxw_u8(w, c->iff2_read); zxw_u8(w, c->block_quirks);
    zxw_u32(w, c->tstates);
}

size_t zx_machine_save_state(ZXMachine *m, const ZXStateMeta *meta, uint8_t *out, size_t cap)
{
    ZXW w; zxw_init(&w);
    ZXW c; zxw_init(&c);                 /* scratch for one chunk */
    zxw_bytes(&w, "ZXST", 4);
    zxw_u16(&w, ST_VERSION); zxw_u16(&w, 0);

    /* META */
    uint32_t flags = 0;
    if (m->tape) flags |= F_HAS_TAPE;
    if (m->trdos_paged) flags |= F_TRDOS_PAGED;
    for (int d = 0; d < 4; d++) if (zx_beta_has_disk(m->beta, d)) flags |= 0x100u << d;
    const char *title = meta && meta->title ? meta->title : "";
    size_t tl = strlen(title);
    if (tl > 1000) tl = 1000;
    zxw_u32(&c, flags);
    zxw_u64(&c, meta ? meta->created : 0);
    zxw_u64(&c, m->frames);
    zxw_u32(&c, m->cpu.tstates);
    zxw_u16(&c, m->cpu.pc);
    zxw_u32(&c, crc32_update(0, m->rom48, sizeof m->rom48));
    zxw_u32(&c, m->have_trdos ? crc32_update(0, m->trdos_rom, sizeof m->trdos_rom) : 0);
    zxw_u16(&c, (uint32_t)tl);
    zxw_bytes(&c, title, tl);
    put_chunk(&w, "META", c.p, c.n, 0);
    c.n = 0;

    /* THMB (kept near the top so a browser needs only the head of the file) */
    if (meta && meta->thumb && meta->thumb_len && meta->thumb_format) {
        zxw_u32(&c, meta->thumb_format);
        zxw_bytes(&c, meta->thumb, meta->thumb_len);
        put_chunk(&w, "THMB", c.p, c.n, 0);
        c.n = 0;
    }

    /* CPU */
    put_cpu(&c, &m->cpu);
    put_chunk(&w, "CPU ", c.p, c.n, 0);
    c.n = 0;

    /* MACH */
    zxw_u64(&c, m->frame_base); zxw_u64(&c, m->frames);
    zxw_u8(&c, (uint32_t)m->trdos_paged);
    zxw_u8(&c, m->border); zxw_u8(&c, m->last_fe);
    zxw_u32(&c, (uint32_t)m->flash_count); zxw_u8(&c, (uint32_t)m->flash_phase);
    zxw_u32(&c, m->fetch_group); zxw_u32(&c, m->fetch_sub); zxw_u32(&c, m->render_tick);
    zxw_u64(&c, m->tape_last); zxw_u8(&c, (uint32_t)m->auto_started);
    zxw_u32(&c, m->fe_reads); zxw_u64(&c, m->last_poll_frame);
    zxw_bytes(&c, m->script_keys, sizeof m->script_keys);
    zxw_u32(&c, (uint32_t)m->autotype_step); zxw_u64(&c, m->autotype_since); zxw_u8(&c, (uint32_t)m->autotype_down);
    put_chunk(&w, "MACH", c.p, c.n, 0);
    c.n = 0;

    /* SETT */
    zxw_u8(&c, (uint32_t)m->fast_load); zxw_u8(&c, (uint32_t)m->auto_tape); zxw_u8(&c, (uint32_t)m->auto_load);
    zxw_u8(&c, (uint32_t)m->auto_trdos); zxw_u8(&c, (uint32_t)m->kempston_enabled); zxw_u8(&c, (uint32_t)m->issue3);
    zxw_u8(&c, (uint32_t)m->tape_sound);
    put_chunk(&w, "SETT", c.p, c.n, 0);
    c.n = 0;

    put_chunk(&w, "RAM ", m->ram, sizeof m->ram, 1);

    zxw_bytes(&c, m->lat_bm, sizeof m->lat_bm);
    zxw_bytes(&c, m->lat_at, sizeof m->lat_at);
    put_chunk(&w, "ULA ", c.p, c.n, 1);
    c.n = 0;

    put_chunk(&w, "FB  ", m->fb, sizeof m->fb, 1);

    /* AUDI: synthesiser state plus the pending part of the delta accumulator. */
    zxw_u32(&c, (uint32_t)m->audio_rate);
    zxw_u64(&c, (uint64_t)m->next_sample);
    zxw_f64(&c, m->integ); zxw_f64(&c, m->hp_prev_in); zxw_f64(&c, m->hp_prev_out);
    zxw_f32(&c, m->cur_level);
    zxw_u32(&c, AUDIO_WINDOW);
    for (int i = 0; i < AUDIO_WINDOW; i++)
        zxw_f64(&c, m->acc[(size_t)(m->next_sample + i) & (ZX_AUDIO_RING - 1)]);
    put_chunk(&w, "AUDI", c.p, c.n, 0);
    c.n = 0;

    if (m->tape) {
        size_t n = zx_tape_save_state(m->tape, NULL, 0);
        uint8_t *buf = n ? (uint8_t *)malloc(n) : NULL;
        if (buf && zx_tape_save_state(m->tape, buf, n) == n) put_chunk(&w, "TAPE", buf, n, 1);
        else w.oom = 1;
        free(buf);
    }
    {
        size_t n = zx_beta_save_state(m->beta, NULL, 0);
        uint8_t *buf = n ? (uint8_t *)malloc(n) : NULL;
        if (buf && zx_beta_save_state(m->beta, buf, n) == n) put_chunk(&w, "BETA", buf, n, 1);
        else w.oom = 1;
        free(buf);
    }

    /* CRC trailer */
    uint32_t crc = crc32_update(0, w.p, w.n);
    zxw_u32(&c, crc);
    put_chunk(&w, "CRC ", c.p, c.n, 0);

    size_t total = w.n;
    int oom = w.oom || c.oom;
    if (!oom && out && cap >= total) memcpy(out, w.p, total);
    zxw_free(&w); zxw_free(&c);
    return oom ? 0 : total;
}

/* ----------------------------------------------------------------- info */
int zx_state_read_info(const uint8_t *data, size_t len, ZXStateInfo *info, char *err, size_t errlen)
{
    if (err && errlen) err[0] = 0;
    Chunk cs[MAX_CHUNKS];
    uint32_t ver = 0;
    int n = split_chunks(data, len, cs, MAX_CHUNKS, &ver, err, errlen);
    if (n < 0) return 0;
    const Chunk *meta = find_chunk(cs, n, "META");
    if (!meta || meta->enc != 0) { zxm_set_err(err, errlen, "State file has no description"); return 0; }
    ZXR r; zxr_init(&r, meta->stored, meta->stored_len);
    memset(info, 0, sizeof *info);
    info->version = ver;
    uint32_t flags = zxr_u32(&r);
    info->created = zxr_u64(&r);
    info->frames = zxr_u64(&r);
    info->tstate = zxr_u32(&r);
    info->pc = (uint16_t)zxr_u16(&r);
    zxr_u32(&r); zxr_u32(&r);
    size_t tl = zxr_u16(&r);
    const uint8_t *t = zxr_take(&r, tl);
    if (r.bad) { zxm_set_err(err, errlen, "Corrupt state file"); return 0; }
    info->has_tape = (flags & F_HAS_TAPE) ? 1 : 0;
    info->trdos_paged = (flags & F_TRDOS_PAGED) ? 1 : 0;
    info->drive_mask = (flags >> 8) & 15;
    info->title = (const char *)t; info->title_len = tl;
    const Chunk *th = find_chunk(cs, n, "THMB");
    if (th && th->enc == 0 && th->stored_len > 4) {
        info->thumb_format = (uint32_t)(th->stored[0] | (th->stored[1] << 8) | (th->stored[2] << 16) | ((uint32_t)th->stored[3] << 24));
        info->thumb = th->stored + 4;
        info->thumb_len = th->stored_len - 4;
    }
    return 1;
}

/* ----------------------------------------------------------------- load */
int zx_machine_load_state_ex(ZXMachine *m, const uint8_t *data, size_t len, unsigned flags, char *err, size_t errlen)
{
    if (err && errlen) err[0] = 0;
    Chunk cs[MAX_CHUNKS];
    int n = split_chunks(data, len, cs, MAX_CHUNKS, NULL, err, errlen);
    if (n < 0) return 0;

    const Chunk *crcc = find_chunk(cs, n, "CRC ");
    if (!crcc || crcc->enc != 0 || crcc->stored_len != 4) { zxm_set_err(err, errlen, "State file is incomplete (no checksum)"); return 0; }
    uint32_t want = (uint32_t)(crcc->stored[0] | (crcc->stored[1] << 8) | (crcc->stored[2] << 16) | ((uint32_t)crcc->stored[3] << 24));
    if (crc32_update(0, data, crcc->header_pos) != want) { zxm_set_err(err, errlen, "State file is corrupt (checksum mismatch)"); return 0; }

    const Chunk *cpuc = find_chunk(cs, n, "CPU "), *machc = find_chunk(cs, n, "MACH"), *ramc = find_chunk(cs, n, "RAM ");
    if (!cpuc || !machc || !ramc) { zxm_set_err(err, errlen, "State file lacks required data"); return 0; }

    int ok = 0;
    uint8_t *t_cpu = NULL, *t_mach = NULL, *t_ram = NULL, *t_ula = NULL, *t_fb = NULL, *t_sett = NULL, *t_aud = NULL, *t_tape = NULL, *t_beta = NULL;
    const uint8_t *d_cpu = chunk_data(cpuc, &t_cpu), *d_mach = chunk_data(machc, &t_mach), *d_ram = chunk_data(ramc, &t_ram);
    const uint8_t *d_ula = NULL, *d_fb = NULL, *d_sett = NULL, *d_aud = NULL, *d_tape = NULL, *d_beta = NULL;
    const Chunk *ulac = find_chunk(cs, n, "ULA "), *fbc = find_chunk(cs, n, "FB  "), *settc = find_chunk(cs, n, "SETT");
    const Chunk *audc = find_chunk(cs, n, "AUDI"), *tapec = find_chunk(cs, n, "TAPE"), *betac = find_chunk(cs, n, "BETA");
    const Chunk *metac = find_chunk(cs, n, "META");
    if (ulac) d_ula = chunk_data(ulac, &t_ula);
    if (fbc) d_fb = chunk_data(fbc, &t_fb);
    if (settc) d_sett = chunk_data(settc, &t_sett);
    if (audc) d_aud = chunk_data(audc, &t_aud);
    if (tapec) d_tape = chunk_data(tapec, &t_tape);
    if (betac) d_beta = chunk_data(betac, &t_beta);
    ZXTape *new_tape = NULL;
    char warn[160] = "";

    if (!d_cpu || !d_mach || !d_ram || (ulac && !d_ula) || (fbc && !d_fb) || (settc && !d_sett) ||
        (audc && !d_aud) || (tapec && !d_tape) || (betac && !d_beta)) {
        zxm_set_err(err, errlen, "Corrupt state file (bad chunk data)");
        goto done;
    }
    if (cpuc->raw_len < 40 || ramc->raw_len != 49152 || (ulac && ulac->raw_len != 2 * 192 * 32) ||
        (fbc && fbc->raw_len != sizeof m->fb)) {
        zxm_set_err(err, errlen, "Corrupt state file (bad chunk size)");
        goto done;
    }

    /* ---- parse everything into locals first, so a bad file changes nothing */
    Z80 cpu = m->cpu;
    {
        ZXR r; zxr_init(&r, d_cpu, cpuc->raw_len);
        cpu.af = (uint16_t)zxr_u16(&r); cpu.bc = (uint16_t)zxr_u16(&r); cpu.de = (uint16_t)zxr_u16(&r); cpu.hl = (uint16_t)zxr_u16(&r);
        cpu.af_ = (uint16_t)zxr_u16(&r); cpu.bc_ = (uint16_t)zxr_u16(&r); cpu.de_ = (uint16_t)zxr_u16(&r); cpu.hl_ = (uint16_t)zxr_u16(&r);
        cpu.ix = (uint16_t)zxr_u16(&r); cpu.iy = (uint16_t)zxr_u16(&r); cpu.sp = (uint16_t)zxr_u16(&r);
        cpu.pc = (uint16_t)zxr_u16(&r); cpu.wz = (uint16_t)zxr_u16(&r);
        cpu.i = (uint8_t)zxr_u8(&r); cpu.r = (uint8_t)zxr_u8(&r); cpu.iff1 = (uint8_t)zxr_u8(&r); cpu.iff2 = (uint8_t)zxr_u8(&r);
        cpu.im = (uint8_t)zxr_u8(&r); cpu.halted = (uint8_t)zxr_u8(&r); cpu.q = (uint8_t)zxr_u8(&r);
        cpu.int_line = (uint8_t)zxr_u8(&r); cpu.nmi_pending = (uint8_t)zxr_u8(&r); cpu.ei_delay = (uint8_t)zxr_u8(&r);
        cpu.data_bus = (uint8_t)zxr_u8(&r); cpu.iff2_read = (uint8_t)zxr_u8(&r); cpu.block_quirks = (uint8_t)zxr_u8(&r);
        cpu.tstates = zxr_u32(&r);
        if (r.bad || cpu.im > 2 || cpu.tstates > 2 * ZX_TSTATES_PER_FRAME) { zxm_set_err(err, errlen, "Corrupt state file (CPU)"); goto done; }
    }

    uint64_t frame_base, frames, tape_last, last_poll_frame, autotype_since;
    uint8_t trdos_paged, border, last_fe, flash_phase, auto_started, autotype_down, script_keys[8];
    uint32_t flash_count, fetch_group, fetch_sub, render_tick, fe_reads;
    int32_t autotype_step;
    {
        ZXR r; zxr_init(&r, d_mach, machc->raw_len);
        frame_base = zxr_u64(&r); frames = zxr_u64(&r);
        trdos_paged = (uint8_t)zxr_u8(&r); border = (uint8_t)zxr_u8(&r); last_fe = (uint8_t)zxr_u8(&r);
        flash_count = zxr_u32(&r); flash_phase = (uint8_t)zxr_u8(&r);
        fetch_group = zxr_u32(&r); fetch_sub = zxr_u32(&r); render_tick = zxr_u32(&r);
        tape_last = zxr_u64(&r); auto_started = (uint8_t)zxr_u8(&r);
        fe_reads = zxr_u32(&r); last_poll_frame = zxr_u64(&r);
        zxr_bytes(&r, script_keys, 8);
        autotype_step = zxr_i32(&r); autotype_since = zxr_u64(&r); autotype_down = (uint8_t)zxr_u8(&r);
        if (r.bad || border > 7 || fetch_group > 192 * 16 || fetch_sub > 3 || render_tick > ZX_TICKS_PER_FRAME ||
            flash_count > 16 || autotype_step < -1 || autotype_step > 8) {
            zxm_set_err(err, errlen, "Corrupt state file (machine)");
            goto done;
        }
    }
    if (trdos_paged && !m->have_trdos) {
        zxm_set_err(err, errlen, "This state was saved inside TR-DOS; load the TR-DOS ROM first (roms/trdos.rom)");
        goto done;
    }

    uint8_t s_fast = (uint8_t)m->fast_load, s_atape = (uint8_t)m->auto_tape, s_aload = (uint8_t)m->auto_load;
    uint8_t s_atrdos = (uint8_t)m->auto_trdos, s_kemp = (uint8_t)m->kempston_enabled, s_i3 = (uint8_t)m->issue3, s_tsound = (uint8_t)m->tape_sound;
    if (d_sett && settc->raw_len >= 7) {
        ZXR r; zxr_init(&r, d_sett, settc->raw_len);
        s_fast = zxr_u8(&r) != 0; s_atape = zxr_u8(&r) != 0; s_aload = zxr_u8(&r) != 0; s_atrdos = zxr_u8(&r) != 0;
        s_kemp = zxr_u8(&r) != 0; s_i3 = zxr_u8(&r) != 0; s_tsound = zxr_u8(&r) != 0;
    }
    if (!(flags & ZX_STATE_APPLY_SETTINGS)) {
        s_fast = (uint8_t)m->fast_load; s_atape = (uint8_t)m->auto_tape; s_aload = (uint8_t)m->auto_load;
        s_atrdos = (uint8_t)m->auto_trdos; s_kemp = (uint8_t)m->kempston_enabled; s_i3 = (uint8_t)m->issue3;
        s_tsound = (uint8_t)m->tape_sound;
    }

    if (tapec) {
        new_tape = zx_tape_load_state(d_tape, tapec->raw_len, err, errlen);
        if (!new_tape) goto done;
    }
    /* ROM check (warning only) */
    if (metac && metac->enc == 0 && metac->stored_len >= 34) {
        ZXR r; zxr_init(&r, metac->stored, metac->stored_len);
        zxr_u32(&r); zxr_u64(&r); zxr_u64(&r); zxr_u32(&r); zxr_u16(&r);
        uint32_t c48 = zxr_u32(&r), ctr = zxr_u32(&r);
        if (c48 != crc32_update(0, m->rom48, sizeof m->rom48))
            snprintf(warn, sizeof warn, "The state was saved with a different 48K ROM; it may not run correctly");
        else if (ctr && m->have_trdos && ctr != crc32_update(0, m->trdos_rom, sizeof m->trdos_rom))
            snprintf(warn, sizeof warn, "The state was saved with a different TR-DOS ROM; it may not run correctly");
    }

    /* The disk interface goes first: it is atomic (unchanged on error) and the
     * last step that can fail. */
    if (betac) {
        if (!zx_beta_load_state(m->beta, d_beta, betac->raw_len, err, errlen)) goto done;
    } else {
        for (int d = 0; d < 4; d++) zx_beta_eject(m->beta, d);
        zx_beta_reset(m->beta);
    }

    /* ---- commit ---------------------------------------------------------- */
    {
        Z80Bus bus = m->cpu.bus;
        m->cpu = cpu;
        m->cpu.bus = bus;
    }
    memcpy(m->ram, d_ram, sizeof m->ram);
    m->frame_base = frame_base; m->frames = frames;
    m->trdos_paged = trdos_paged;
    m->border = border; m->last_fe = last_fe;
    m->flash_count = (int)flash_count; m->flash_phase = flash_phase;
    m->fetch_group = fetch_group; m->fetch_sub = fetch_sub; m->render_tick = render_tick;
    m->tape_last = tape_last; m->auto_started = auto_started;
    m->fe_reads = fe_reads; m->last_poll_frame = last_poll_frame;
    memcpy(m->script_keys, script_keys, 8);
    m->autotype_step = autotype_step; m->autotype_since = autotype_since; m->autotype_down = autotype_down;
    m->fast_load = s_fast; m->auto_tape = s_atape; m->auto_load = s_aload; m->auto_trdos = s_atrdos;
    m->kempston_enabled = s_kemp; m->issue3 = s_i3; m->tape_sound = s_tsound;

    if (d_ula) { memcpy(m->lat_bm, d_ula, sizeof m->lat_bm); memcpy(m->lat_at, d_ula + sizeof m->lat_bm, sizeof m->lat_at); }
    else { memset(m->lat_bm, 0, sizeof m->lat_bm); memset(m->lat_at, 0, sizeof m->lat_at); }
    if (d_fb) memcpy(m->fb, d_fb, sizeof m->fb);

    if (m->tape) zx_tape_free(m->tape);
    m->tape = new_tape; new_tape = NULL;
    /* audio: continue the synthesiser exactly if the rate and mixing match */
    {
        float level = zx_machine_compute_level(m);
        int exact = 0;
        if (d_aud && audc->raw_len >= 4 + 8 + 24 + 4 + 4 + AUDIO_WINDOW * 8) {
            ZXR r; zxr_init(&r, d_aud, audc->raw_len);
            uint32_t rate = zxr_u32(&r);
            int64_t next = (int64_t)zxr_u64(&r);
            double integ = zxr_f64(&r), hpi = zxr_f64(&r), hpo = zxr_f64(&r);
            float cur = zxr_f32(&r);
            uint32_t win = zxr_u32(&r);
            if (!r.bad && (int)rate == m->audio_rate && cur == level && win == AUDIO_WINDOW) {
                memset(m->acc, 0, ZX_AUDIO_RING * sizeof(double));
                for (uint32_t i = 0; i < win; i++) m->acc[(size_t)(next + i) & (ZX_AUDIO_RING - 1)] = zxr_f64(&r);
                m->next_sample = next; m->integ = integ; m->hp_prev_in = hpi; m->hp_prev_out = hpo;
                m->cur_level = cur;
                m->out_head = m->out_count = 0;
                exact = !r.bad;
            }
        }
        if (!exact) {
            m->cur_level = level;
            zx_audio_reset(m, zx_machine_abs(m));
        }
    }
    ok = 1;
    if (warn[0]) zxm_set_err(err, errlen, warn);

done:
    if (new_tape) zx_tape_free(new_tape);
    free(t_cpu); free(t_mach); free(t_ram); free(t_ula); free(t_fb); free(t_sett); free(t_aud); free(t_tape); free(t_beta);
    return ok;
}

int zx_machine_load_state(ZXMachine *m, const uint8_t *data, size_t len, char *err, size_t errlen)
{
    return zx_machine_load_state_ex(m, data, len, 0, err, errlen);
}
