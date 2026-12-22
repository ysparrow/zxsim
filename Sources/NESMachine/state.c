/*
 * state.c - NES save states ("NSST" files, extension .nesstate).
 *
 * A state restores the machine exactly: what it runs afterwards is identical to
 * what the saved machine would have run. Only derived data (bank maps, filter
 * coefficients) and host data (pads, unread audio) are left out.
 *
 * File layout, all little endian:
 *   "NSST"  u16 version (1)  u16 reserved (0)
 *   chunks, each:  char id[4], u32 length, bytes
 *   The last chunk is "CRC ": CRC-32 of every byte before its header.
 * Unknown chunks are skipped. Chunks:
 *   META  date, frame count, ROM CRC, region and region choice, ROM name, title
 *   THMB  optional thumbnail supplied by the app (u32 format, image bytes)
 *   CPU   6502 registers, interrupt latches, cycle count
 *   PPU   the whole PPU
 *   APU   channels, frame counter, DMC, timing
 *   SYNT  output synthesis (resampler and filters); tied to the output rate
 *   DMA   OAM/DMC DMA and controller read timing
 *   MACH  master clocks, frame count, RAM, open bus, controller shifters
 *   CART  nametable RAM, CHR RAM, PRG RAM, battery dirty flag
 *   MAPR  mapper number and its registers
 *   FB    the framebuffer
 *
 * Loading builds a copy of the machine and takes it over only when everything
 * in the file has been read and checked, so a bad file changes nothing.
 */
#include <stdio.h>
#include "nes_internal.h"

#define ST_VERSION  1
#define TITLE_MAX   1000
#define TIME_LIMIT  ((uint64_t)1 << 62)     /* clocks: far beyond any session */
#define TIMER_RANGE ((uint64_t)1 << 20)     /* how far an APU timer may be from now */
#define FB_PIXELS   (NES_SCREEN_W * NES_SCREEN_H)

static void set_err(char *err, size_t el, const char *msg) { if (err && el) snprintf(err, el, "%s", msg); }

/* ------------------------------------------------------------------ fields */
/* One list of fields per structure serves both directions: w set = write. */
typedef struct { ZXW *w; ZXR *r; } IO;

static void io8(IO *io, uint8_t *v) { if (io->w) zxw_u8(io->w, *v); else *v = (uint8_t)zxr_u8(io->r); }
static void io16(IO *io, uint16_t *v) { if (io->w) zxw_u16(io->w, *v); else *v = (uint16_t)zxr_u16(io->r); }
static void io32(IO *io, uint32_t *v) { if (io->w) zxw_u32(io->w, *v); else *v = zxr_u32(io->r); }
static void io64(IO *io, uint64_t *v) { if (io->w) zxw_u64(io->w, *v); else *v = zxr_u64(io->r); }
static void io_bytes(IO *io, uint8_t *v, size_t n)
{
    if (io->w) zxw_bytes(io->w, v, n);
    else if (n) zxr_bytes(io->r, v, n);
}
/* Signed values travel as their two's complement bits. */
static void ios16(IO *io, int16_t *v) { uint16_t u = (uint16_t)*v; io16(io, &u); if (!io->w) memcpy(v, &u, 2); }
static void ios32(IO *io, int32_t *v) { uint32_t u = (uint32_t)*v; io32(io, &u); if (!io->w) memcpy(v, &u, 4); }
static void ios64(IO *io, int64_t *v) { uint64_t u = (uint64_t)*v; io64(io, &u); if (!io->w) memcpy(v, &u, 8); }

static void io_cpu(IO *io, M6502 *c)
{
    io16(io, &c->pc);
    io8(io, &c->a); io8(io, &c->x); io8(io, &c->y); io8(io, &c->s); io8(io, &c->p);
    io8(io, &c->jammed); io8(io, &c->nmi_line); io8(io, &c->irq_line); io8(io, &c->nmi_prev);
    io8(io, &c->nmi_pending); io8(io, &c->poll_nmi); io8(io, &c->poll_irq); io8(io, &c->take_int);
    io64(io, &c->cycles);
}

static void io_ppu(IO *io, NESPpu *p)
{
    io64(io, &p->dots);
    ios16(io, &p->scanline); ios16(io, &p->dot);
    io8(io, &p->ctrl); io8(io, &p->mask); io8(io, &p->status); io8(io, &p->oam_addr);
    io8(io, &p->x); io8(io, &p->w);
    io16(io, &p->v); io16(io, &p->t); io16(io, &p->v_next);
    io8(io, &p->v_delay); io8(io, &p->rendering); io8(io, &p->warm); io8(io, &p->odd);
    io8(io, &p->suppress_vbl); io8(io, &p->read_buffer); io8(io, &p->latch);
    for (int i = 0; i < 8; i++) io32(io, &p->latch_stamp[i]);
    io32(io, &p->frames);
    io16(io, &p->bus);
    io8(io, &p->nt_byte); io8(io, &p->at_bits); io8(io, &p->lo_byte); io8(io, &p->hi_byte);
    io16(io, &p->bg_lo); io16(io, &p->bg_hi); io16(io, &p->at_lo); io16(io, &p->at_hi);
    io8(io, &p->oam_latch); io8(io, &p->sec_index); io8(io, &p->copy); io8(io, &p->eval_done);
    io8(io, &p->zero_next); io8(io, &p->zero_line); io8(io, &p->spr_count);
    io_bytes(io, p->spr_lo, sizeof p->spr_lo); io_bytes(io, p->spr_hi, sizeof p->spr_hi);
    io_bytes(io, p->spr_attr, sizeof p->spr_attr); io_bytes(io, p->spr_x, sizeof p->spr_x);
    io_bytes(io, p->oam, sizeof p->oam); io_bytes(io, p->sec, sizeof p->sec);
    io_bytes(io, p->palette, sizeof p->palette);
    io8(io, &p->frame_done); io8(io, &p->frame_phase); io8(io, &p->done_phase);
    /* Not rebuilt from spr_*: they are half replaced if rendering was switched
     * off in the middle of the sprite fetches. Any byte value is safe in it. */
    io_bytes(io, p->spr_line, sizeof p->spr_line);
}

static void io_envelope(IO *io, NESEnvelope *e) { io8(io, &e->reg); io8(io, &e->start); io8(io, &e->divider); io8(io, &e->decay); }

static void io_apu(IO *io, NESApu *a)
{
    io8(io, &a->frame_irq); io8(io, &a->dmc_irq); io8(io, &a->dmc_request);
    io16(io, &a->dmc_address); io64(io, &a->dmc_start);
    io64(io, &a->cycle); io64(io, &a->event);
    for (int i = 0; i < 2; i++) {
        NESPulse *p = &a->pulse[i];
        io_envelope(io, &p->env);
        io8(io, &p->sweep); io8(io, &p->sweep_divider); io8(io, &p->sweep_reload);
        io8(io, &p->step); io8(io, &p->length);
        io16(io, &p->period); io64(io, &p->next);
    }
    NESTriangle *t = &a->tri;
    io8(io, &t->linear_reg); io8(io, &t->linear); io8(io, &t->reload); io8(io, &t->step); io8(io, &t->length);
    io16(io, &t->period); io64(io, &t->next);
    NESNoise *n = &a->noise;
    io_envelope(io, &n->env);
    io8(io, &n->mode); io8(io, &n->period); io8(io, &n->length); io16(io, &n->lfsr); io64(io, &n->next);
    NESDmc *d = &a->dmc;
    io8(io, &d->irq_enabled); io8(io, &d->loop); io8(io, &d->rate); io8(io, &d->level);
    io8(io, &d->shift); io8(io, &d->bits); io8(io, &d->silence); io8(io, &d->buffer); io8(io, &d->buffer_full);
    io8(io, &d->disable_delay); io8(io, &d->abort);
    io16(io, &d->sample_addr); io16(io, &d->sample_length); io16(io, &d->remaining);
    io64(io, &d->next); io64(io, &d->ready); io64(io, &d->ended);
    io8(io, &a->enabled); io8(io, &a->length_clocked); io8(io, &a->halt);
    io8(io, &a->write_pending); io8(io, &a->load_pending);
    io_bytes(io, a->load_value, sizeof a->load_value);
    io64(io, &a->frame_base); io64(io, &a->frame_next);
    io8(io, &a->frame_mode); io8(io, &a->frame_active); io8(io, &a->frame_delay); io8(io, &a->frame_irq_clear);
}

static void io_synth(IO *io, NESApu *a)
{
    io64(io, &a->sample_acc);
    io32(io, &a->mix_key); ios32(io, &a->level); io32(io, &a->ring_pos);
    for (int i = 0; i < NES_APU_RING; i++) ios64(io, &a->ring[i]);
    ios64(io, &a->integ); ios64(io, &a->hp1_in); ios64(io, &a->hp1_out);
    ios64(io, &a->hp2_out); ios64(io, &a->lp_out);
}

static void io_dma(IO *io, NESDma *d)
{
    io8(io, &d->oam_pending); io8(io, &d->page); io8(io, &d->cpu_bus);
    io64(io, &d->pad_read[0]); io64(io, &d->pad_read[1]);
    io8(io, &d->pad_bit[0]); io8(io, &d->pad_bit[1]);
    io64(io, &d->strobe_cycle);
}

static void io_machine(IO *io, NESMachine *m)
{
    io64(io, &m->cycles); io64(io, &m->master); io64(io, &m->ppu_master); io64(io, &m->frames);
    io_bytes(io, m->ram, sizeof m->ram);
    io8(io, &m->open_bus); io8(io, &m->strobe);
    io8(io, &m->pad_shift[0]); io8(io, &m->pad_shift[1]);
}

static void io_cart(IO *io, NESCart *c)
{
    uint32_t chr = c->chr_ram_size, prg = c->prg_ram_size;
    io32(io, &chr); io32(io, &prg);
    if (chr != c->chr_ram_size || prg != c->prg_ram_size) { io->r->bad = 1; return; }
    io_bytes(io, c->vram, sizeof c->vram);
    io_bytes(io, c->chr_ram, c->chr_ram_size);
    io_bytes(io, c->prg_ram, c->prg_ram_size);
    io8(io, &c->battery_dirty);
}

/* -------------------------------------------------------------- validation */
/* Everything used as an index or a loop bound, and everything that could
 * overflow or make a catch-up loop run for ages. */
static int cpu_ok(const M6502 *c) { return c->cycles < TIME_LIMIT; }

static int ppu_ok(const NESPpu *p, const NESTiming *t)
{
    for (int i = 0; i < 32; i++)
        if (p->palette[i] > 0x3F) return 0;
    return p->scanline >= 0 && p->scanline < (int)t->lines && p->dot >= 0 && p->dot <= 340 &&
           p->dots < TIME_LIMIT && p->x <= 7 && p->w <= 1 && p->v <= 0x7FFF && p->t <= 0x7FFF &&
           p->v_next <= 0x7FFF && p->v_delay <= 3 && p->bus <= 0x3FFF && p->at_bits <= 3 &&
           p->copy <= 3 && p->sec_index <= 32 && p->spr_count <= 8 && p->frame_phase < 12 && p->done_phase < 12;
}

static int near_now(uint64_t t, uint64_t now) { return t < TIME_LIMIT && t + TIMER_RANGE >= now && t <= now + TIMER_RANGE; }

static int envelope_ok(const NESEnvelope *e) { return e->divider <= 15 && e->decay <= 15; }

static int apu_ok(const NESApu *a)
{
    const uint64_t now = a->cycle;
    if (now >= TIME_LIMIT || !near_now(a->event, now) || !near_now(a->frame_next, now) || a->frame_base > now)
        return 0;
    for (int i = 0; i < 2; i++) {
        const NESPulse *p = &a->pulse[i];
        if (!envelope_ok(&p->env) || p->step > 7 || p->period > 0x7FF || !near_now(p->next, now)) return 0;
    }
    if (a->tri.step > 31 || a->tri.period > 0x7FF || !near_now(a->tri.next, now)) return 0;
    if (!envelope_ok(&a->noise.env) || a->noise.period > 15 || a->noise.lfsr > 0x7FFF ||
        !near_now(a->noise.next, now))
        return 0;
    return a->dmc.rate <= 15 && a->dmc.level <= 127 && a->dmc.bits >= 1 && a->dmc.bits <= 8 &&
           near_now(a->dmc.next, now) && a->dmc_start < TIME_LIMIT && a->dmc.ready < TIME_LIMIT &&
           a->dmc.ended < TIME_LIMIT;
}

static int within(int64_t v, int bits) { return v >= -((int64_t)1 << bits) && v <= ((int64_t)1 << bits); }

static int synth_ok(const NESApu *a)
{
    for (int i = 0; i < NES_APU_RING; i++)
        if (!within(a->ring[i], 42)) return 0;
    return a->sample_acc < a->cpu_hz_num && a->ring_pos < NES_APU_RING && a->level >= 0 &&
           a->level <= (1 << 26) && within(a->integ, 44) && within(a->hp1_in, 28) &&
           within(a->hp1_out, 28) && within(a->hp2_out, 28) && within(a->lp_out, 28);
}

static int machine_ok(const NESMachine *m)
{
    return m->cycles < TIME_LIMIT && m->master < TIME_LIMIT && m->ppu_master <= m->master &&
           m->master - m->ppu_master <= 16 && m->strobe <= 1;
}

/* ------------------------------------------------------------------ chunks */
typedef struct { const uint8_t *p; uint32_t len; size_t header_pos; char id[4]; } Chunk;
#define MAX_CHUNKS 32

/* Returns the number of chunks, or -1 with err set. */
static int split_chunks(const uint8_t *d, size_t n, Chunk *out, uint32_t *version, char *err, size_t el)
{
    if (!d || n < 8 || memcmp(d, "NSST", 4)) { set_err(err, el, "Not a ZXSim NES state file"); return -1; }
    const uint32_t ver = (uint32_t)(d[4] | (d[5] << 8));
    if (ver > ST_VERSION) { set_err(err, el, "This state file was made by a newer version of ZXSim"); return -1; }
    if (ver < 1) { set_err(err, el, "Corrupt state file"); return -1; }
    *version = ver;
    ZXR r;
    zxr_init(&r, d, n);
    zxr_take(&r, 8);
    int count = 0;
    while (r.pos < n) {
        if (count >= MAX_CHUNKS) { set_err(err, el, "Too many chunks in state file"); return -1; }
        Chunk *c = &out[count++];
        c->header_pos = r.pos;
        const uint8_t *id = zxr_take(&r, 4);
        c->len = zxr_u32(&r);
        c->p = zxr_take(&r, c->len);
        if (!id || r.bad) { set_err(err, el, "Truncated state file"); return -1; }
        memcpy(c->id, id, 4);
    }
    return count;
}

static const Chunk *find_chunk(const Chunk *cs, int n, const char *id)
{
    for (int i = 0; i < n; i++)
        if (!memcmp(cs[i].id, id, 4)) return &cs[i];
    return NULL;
}

static void put_chunk(ZXW *out, const char *id, ZXW *body)
{
    zxw_bytes(out, id, 4);
    zxw_u32(out, (uint32_t)body->n);
    zxw_bytes(out, body->p, body->n);
    out->oom |= body->oom;
    body->n = 0;
}

typedef struct {
    uint64_t created, frames;
    uint32_t crc;
    uint8_t region, region_choice;
    const uint8_t *name, *title;
    size_t name_len, title_len;
} Meta;

static int read_meta(const Chunk *cs, int n, Meta *out, char *err, size_t el)
{
    const Chunk *c = find_chunk(cs, n, "META");
    if (!c) { set_err(err, el, "State file has no description"); return 0; }
    ZXR r;
    zxr_init(&r, c->p, c->len);
    out->created = zxr_u64(&r);
    out->frames = zxr_u64(&r);
    out->crc = zxr_u32(&r);
    out->region = (uint8_t)zxr_u8(&r);
    out->region_choice = (uint8_t)zxr_u8(&r);
    out->name_len = zxr_u16(&r);
    out->name = zxr_take(&r, out->name_len);
    out->title_len = zxr_u16(&r);
    out->title = zxr_take(&r, out->title_len);
    if (r.bad || out->region < NES_REGION_NTSC || out->region > NES_REGION_DENDY ||
        out->region_choice > NES_REGION_DENDY) {
        set_err(err, el, "Corrupt state file (description)");
        return 0;
    }
    return 1;
}

/* -------------------------------------------------------------------- save */
size_t nes_machine_save_state(NESMachine *m, const NESStateMeta *meta, uint8_t *out, size_t cap)
{
    if (!m || !m->has_cart) return 0;
    ZXW w, c;
    zxw_init(&w);
    zxw_init(&c);
    IO io = { &c, NULL };
    zxw_bytes(&w, "NSST", 4);
    zxw_u16(&w, ST_VERSION);
    zxw_u16(&w, 0);

    const char *title = meta && meta->title ? meta->title : "";
    size_t title_len = strlen(title), name_len = strlen(m->cart.info.name);
    if (title_len > TITLE_MAX) title_len = TITLE_MAX;
    zxw_u64(&c, meta ? meta->created : 0);
    zxw_u64(&c, m->frames);
    zxw_u32(&c, m->cart.info.crc32);
    zxw_u8(&c, (uint32_t)m->region);
    zxw_u8(&c, (uint32_t)m->region_choice);
    zxw_u16(&c, (uint32_t)name_len);
    zxw_bytes(&c, m->cart.info.name, name_len);
    zxw_u16(&c, (uint32_t)title_len);
    zxw_bytes(&c, title, title_len);
    put_chunk(&w, "META", &c);

    /* Near the top, so that a browser finds it quickly. */
    if (meta && meta->thumb && meta->thumb_len && meta->thumb_len < (1u << 24) && meta->thumb_format) {
        zxw_u32(&c, meta->thumb_format);
        zxw_bytes(&c, meta->thumb, meta->thumb_len);
        put_chunk(&w, "THMB", &c);
    }

    io_cpu(&io, &m->cpu);        put_chunk(&w, "CPU ", &c);
    io_ppu(&io, &m->ppu);        put_chunk(&w, "PPU ", &c);
    io_apu(&io, &m->apu);        put_chunk(&w, "APU ", &c);
    zxw_u32(&c, (uint32_t)m->apu.rate);
    io_synth(&io, &m->apu);      put_chunk(&w, "SYNT", &c);
    io_dma(&io, &m->dma);        put_chunk(&w, "DMA ", &c);
    io_machine(&io, m);          put_chunk(&w, "MACH", &c);
    io_cart(&io, &m->cart);      put_chunk(&w, "CART", &c);
    zxw_u16(&c, (uint32_t)m->cart.info.mapper);
    zxw_u8(&c, (uint32_t)m->cart.info.submapper);
    if (m->cart.ops->save) m->cart.ops->save(&m->cart, &c);
    put_chunk(&w, "MAPR", &c);
    for (int i = 0; i < FB_PIXELS; i++) zxw_u16(&c, m->fb[i]);
    put_chunk(&w, "FB  ", &c);

    zxw_u32(&c, w.oom ? 0 : nes_crc32(0, w.p, w.n));
    put_chunk(&w, "CRC ", &c);

    const size_t total = w.n;
    const int oom = w.oom || c.oom;
    if (!oom && out && cap >= total) memcpy(out, w.p, total);
    zxw_free(&w);
    zxw_free(&c);
    return oom ? 0 : total;
}

/* -------------------------------------------------------------------- info */
int nes_state_read_info(const uint8_t *data, size_t len, NESStateInfo *info, char *err, size_t errlen)
{
    if (err && errlen) err[0] = 0;
    Chunk cs[MAX_CHUNKS];
    uint32_t version = 0;
    Meta meta;
    const int n = split_chunks(data, len, cs, &version, err, errlen);
    if (n < 0 || !read_meta(cs, n, &meta, err, errlen)) return 0;
    memset(info, 0, sizeof *info);
    info->version = version;
    info->created = meta.created;
    info->frames = meta.frames;
    info->region = (NESRegion)meta.region;
    info->rom_crc32 = meta.crc;
    info->rom_name = (const char *)meta.name;
    info->rom_name_len = meta.name_len;
    info->title = (const char *)meta.title;
    info->title_len = meta.title_len;
    const Chunk *th = find_chunk(cs, n, "THMB");
    if (th && th->len > 4) {
        ZXR r;
        zxr_init(&r, th->p, th->len);
        info->thumb_format = zxr_u32(&r);
        info->thumb = th->p + 4;
        info->thumb_len = th->len - 4;
    }
    return 1;
}

/* -------------------------------------------------------------------- load */
/* A copy of the machine with cartridge RAM of its own, or NULL. */
static NESMachine *clone_machine(const NESMachine *m)
{
    NESMachine *n = (NESMachine *)malloc(sizeof *n);
    if (!n) return NULL;
    memcpy(n, m, sizeof *n);
    NESCart *c = &n->cart;
    c->chr_ram = c->chr_ram_size ? (uint8_t *)calloc(1, c->chr_ram_size) : NULL;
    c->prg_ram = c->prg_ram_size ? (uint8_t *)calloc(1, c->prg_ram_size) : NULL;
    if ((c->chr_ram_size && !c->chr_ram) || (c->prg_ram_size && !c->prg_ram)) {
        free(c->chr_ram);
        free(c->prg_ram);
        free(n);
        return NULL;
    }
    if (!c->chr_rom) c->chr = c->chr_ram;
    return n;
}

/* Reads a whole chunk with `io_fn`; it must use up exactly its length. */
#define READ_CHUNK(id, stmt)                                         \
    do {                                                             \
        const Chunk *ch = find_chunk(cs, count, id);                 \
        if (!ch) { bad = id; goto done; }                            \
        zxr_init(&r, ch->p, ch->len);                                \
        stmt;                                                        \
        if (r.bad || r.pos != r.n) { bad = id; goto done; }          \
    } while (0)

int nes_machine_load_state(NESMachine *m, const uint8_t *data, size_t len, char *err, size_t errlen)
{
    if (err && errlen) err[0] = 0;
    Chunk cs[MAX_CHUNKS];
    uint32_t version = 0;
    Meta meta;
    const int count = split_chunks(data, len, cs, &version, err, errlen);
    if (count < 0) return 0;

    const Chunk *crc = count ? &cs[count - 1] : NULL;
    if (!crc || memcmp(crc->id, "CRC ", 4) || crc->len != 4) {
        set_err(err, errlen, "State file is incomplete (no checksum)");
        return 0;
    }
    ZXR r;
    zxr_init(&r, crc->p, crc->len);
    if (zxr_u32(&r) != nes_crc32(0, data, crc->header_pos)) {
        set_err(err, errlen, "State file is corrupt (checksum mismatch)");
        return 0;
    }
    if (!read_meta(cs, count, &meta, err, errlen)) return 0;

    if (!m->has_cart || m->cart.info.crc32 != meta.crc) {
        char name[128];
        size_t k = 0;
        for (; k < meta.name_len && k < sizeof name - 1; k++)
            name[k] = meta.name[k] < 32 || meta.name[k] == 127 ? '?' : (char)meta.name[k];
        name[k] = 0;
        if (err && errlen)
            snprintf(err, errlen, "This state needs the game \"%s\" (CRC %08X); load it first", name,
                     (unsigned)meta.crc);
        return 0;
    }

    NESMachine *n = clone_machine(m);
    if (!n) { set_err(err, errlen, "out of memory"); return 0; }
    const char *bad = NULL;
    int ok = 0;
    IO io = { NULL, &r };

    n->region = (NESRegion)meta.region;
    n->region_choice = (NESRegion)meta.region_choice;
    n->timing = nes_timing(n->region);
    nes_apu_set_region(&n->apu, n->region);
    nes_cart_power(&n->cart);

    READ_CHUNK("CPU ", io_cpu(&io, &n->cpu));
    READ_CHUNK("PPU ", io_ppu(&io, &n->ppu));
    READ_CHUNK("APU ", io_apu(&io, &n->apu));
    READ_CHUNK("DMA ", io_dma(&io, &n->dma));
    READ_CHUNK("MACH", io_machine(&io, n));
    READ_CHUNK("CART", io_cart(&io, &n->cart));
    READ_CHUNK("FB  ", for (int i = 0; i < FB_PIXELS; i++) n->fb[i] = (uint16_t)(zxr_u16(&r) & NES_PIXEL_MASK));
    if (!cpu_ok(&n->cpu)) { bad = "CPU "; goto done; }
    if (!ppu_ok(&n->ppu, n->timing)) { bad = "PPU "; goto done; }
    if (!apu_ok(&n->apu)) { bad = "APU "; goto done; }
    if (!machine_ok(n)) { bad = "MACH"; goto done; }

    {
        const Chunk *ch = find_chunk(cs, count, "MAPR");
        if (!ch) { bad = "MAPR"; goto done; }
        zxr_init(&r, ch->p, ch->len);
        const uint32_t mapper = zxr_u16(&r), submapper = zxr_u8(&r);
        if (r.bad) { bad = "MAPR"; goto done; }
        if ((int)mapper != n->cart.info.mapper || (int)submapper != n->cart.info.submapper) {
            set_err(err, errlen, "This state was saved with a different header of this game (another mapper)");
            goto done;
        }
        if (n->cart.ops->load && !n->cart.ops->load(&n->cart, &r)) { bad = "MAPR"; goto done; }
        if (r.bad || r.pos != r.n) { bad = "MAPR"; goto done; }
    }

    /* The output synthesis only fits the rate it was made at; with another one
     * the sound starts afresh and nothing else differs. */
    {
        const Chunk *ch = find_chunk(cs, count, "SYNT");
        if (!ch) { bad = "SYNT"; goto done; }
        zxr_init(&r, ch->p, ch->len);
        if (zxr_u32(&r) == (uint32_t)n->apu.rate) {
            io_synth(&io, &n->apu);
            if (r.bad || r.pos != r.n || !synth_ok(&n->apu)) { bad = "SYNT"; goto done; }
            n->apu.out_head = n->apu.pending = 0;
        } else {
            nes_apu_set_rate(&n->apu, n->apu.rate);
        }
    }
    ok = 1;

done:
    if (bad && err && errlen) snprintf(err, errlen, "Corrupt state file (%.4s)", bad);
    if (ok) {
        free(m->cart.chr_ram);
        free(m->cart.prg_ram);
        memcpy(m, n, sizeof *m);
    } else {
        free(n->cart.chr_ram);
        free(n->cart.prg_ram);
    }
    free(n);
    return ok;
}
