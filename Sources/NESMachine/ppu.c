/*
 * ppu.c - 2C02 / 2C07 / Dendy PPU, one dot per call.
 *
 * nes_ppu_tick() advances the beam and then does that dot's work, so between
 * ticks (scanline, dot) is the last dot executed. Fetches take two dots: the
 * address goes on the bus in the first and the byte is read in the second.
 */
#include "nes_internal.h"

/* Palette contents after power-on, as measured on a front-loader. */
static const uint8_t power_palette[32] = {
    0x09, 0x01, 0x00, 0x01, 0x00, 0x02, 0x02, 0x0D, 0x08, 0x10, 0x08, 0x24, 0x00, 0x00, 0x04, 0x2C,
    0x09, 0x01, 0x34, 0x03, 0x00, 0x04, 0x00, 0x14, 0x08, 0x3A, 0x00, 0x02, 0x00, 0x20, 0x2C, 0x08
};

#define OPEN_BUS_FRAMES 36          /* about 600 ms */

static inline int pre_line(const NESMachine *m) { return m->timing->lines - 1; }

static inline int drawing(const NESMachine *m)
{
    const NESPpu *p = &m->ppu;
    return p->rendering && (p->scanline < 240 || p->scanline == pre_line(m));
}

static inline void set_bus(NESMachine *m, uint16_t addr)
{
    addr &= 0x3FFF;
    if (addr == m->ppu.bus) return;
    m->ppu.bus = addr;
    if (m->has_cart && m->cart.ops->ppu_addr) m->cart.ops->ppu_addr(&m->cart, addr, m->ppu.dots);
}

static inline uint8_t vread(NESMachine *m, unsigned flags)
{
    if (!m->has_cart) return 0;
    if (m->ppu.ctrl & 0x20) flags |= NES_PPU_TALL;
    return m->cart.ops->ppu_read(&m->cart, m->ppu.bus, flags);
}

/* ------------------------------------------------------------------ scroll */
static inline void inc_x(NESPpu *p)
{
    if ((p->v & 0x001F) == 31) p->v = (uint16_t)((p->v & ~0x001F) ^ 0x0400);
    else p->v++;
}

static inline void inc_y(NESPpu *p)
{
    if ((p->v & 0x7000) != 0x7000) { p->v += 0x1000; return; }
    p->v &= (uint16_t)~0x7000;
    int y = (p->v >> 5) & 31;
    if (y == 29) { y = 0; p->v ^= 0x0800; }
    else if (y == 31) y = 0;
    else y++;
    p->v = (uint16_t)((p->v & ~0x03E0) | (y << 5));
}

/* -------------------------------------------------------------- background */
static inline void reload_shifters(NESPpu *p)
{
    p->bg_lo = (uint16_t)((p->bg_lo & 0xFF00) | p->lo_byte);
    p->bg_hi = (uint16_t)((p->bg_hi & 0xFF00) | p->hi_byte);
    p->at_lo = (uint16_t)((p->at_lo & 0xFF00) | ((p->at_bits & 1) ? 0xFF : 0));
    p->at_hi = (uint16_t)((p->at_hi & 0xFF00) | ((p->at_bits & 2) ? 0xFF : 0));
}

/* Dots 1-256 and 321-336. */
static void bg_fetch(NESMachine *m)
{
    NESPpu *p = &m->ppu;
    const uint16_t pattern = (uint16_t)(((p->ctrl & 0x10) << 8) | (p->nt_byte << 4) | ((p->v >> 12) & 7));
    switch (p->dot & 7) {
    case 1: set_bus(m, (uint16_t)(0x2000 | (p->v & 0x0FFF))); break;
    case 2: p->nt_byte = vread(m, NES_PPU_BG); break;
    case 3: set_bus(m, (uint16_t)(0x23C0 | (p->v & 0x0C00) | ((p->v >> 4) & 0x38) | ((p->v >> 2) & 7))); break;
    case 4: p->at_bits = (uint8_t)((vread(m, NES_PPU_BG) >> (((p->v >> 4) & 4) | (p->v & 2))) & 3); break;
    case 5: set_bus(m, pattern); break;
    case 6: p->lo_byte = vread(m, NES_PPU_BG); break;
    case 7: set_bus(m, (uint16_t)(pattern + 8)); break;
    case 0: p->hi_byte = vread(m, NES_PPU_BG); inc_x(p); break;
    }
}

/* ----------------------------------------------------------------- sprites */
static inline int sprite_height(const NESPpu *p) { return (p->ctrl & 0x20) ? 16 : 8; }

/* Dots 65-256 of a visible line: odd dots read OAM, even dots act on it. */
static void evaluate(NESMachine *m)
{
    NESPpu *p = &m->ppu;
    if (p->dot & 1) { p->oam_latch = p->oam[p->oam_addr]; return; }

    const unsigned row = (unsigned)(p->scanline - p->oam_latch);
    const int in_range = row < (unsigned)sprite_height(p);
    unsigned next = p->oam_addr;

    if (p->eval_done) {
        next += 4;
    } else if (p->sec_index < 32) {
        p->sec[p->sec_index] = p->oam_latch;
        if (p->copy || in_range) {
            if (!p->copy && p->dot == 66) p->zero_next = 1;
            p->sec_index++;
            p->copy = (uint8_t)((p->copy + 1) & 3);
            next += 1;
            if (!p->copy && next > 255) p->eval_done = 1;
        } else {
            next += 4;
            if (next > 255) p->eval_done = 1;
            next &= 0xFC;
        }
    } else {                                    /* eight found: look for a ninth */
        if (p->copy || in_range) {
            if (!p->copy) p->status |= 0x20;
            p->copy = (uint8_t)((p->copy + 1) & 3);
            next += 1;
            if (!p->copy) p->eval_done = 1;
        } else {                                /* the hardware bug: m advances too */
            if (next + 4 > 255) p->eval_done = 1;
            next = ((next + 4) & 0xFC) | ((next + 1) & 3);
        }
    }
    p->oam_addr = (uint8_t)next;
}

static inline uint8_t reverse_bits(uint8_t b)
{
    b = (uint8_t)((b >> 4) | (b << 4));
    b = (uint8_t)(((b & 0xCC) >> 2) | ((b & 0x33) << 2));
    return (uint8_t)(((b & 0xAA) >> 1) | ((b & 0x55) << 1));
}

void nes_ppu_build_sprites(NESPpu *p)
{
    memset(p->spr_line, 0, sizeof p->spr_line);
    /* Backwards, so that the lowest numbered opaque sprite ends up on top. */
    for (int i = p->spr_count - 1; i >= 0; i--) {
        const uint8_t base = (uint8_t)(0x10 + (p->spr_attr[i] & 3) * 4 + ((p->spr_attr[i] & 0x20) ? 32 : 0) +
                                       (i == 0 && p->zero_line ? 64 : 0));
        for (int off = 0; off < 8 && p->spr_x[i] + off < NES_SCREEN_W; off++) {
            const unsigned pix = ((p->spr_lo[i] >> (7 - off)) & 1) | (((p->spr_hi[i] >> (7 - off)) & 1) << 1);
            if (pix) p->spr_line[p->spr_x[i] + off] = (uint8_t)(base + pix);
        }
    }
}

/* Dots 257-320: two garbage nametable fetches and two pattern fetches each. */
static void sprite_fetch(NESMachine *m)
{
    NESPpu *p = &m->ppu;
    const int k = p->dot - 257, n = k >> 3, step = k & 7;
    const int found = n < (p->sec_index >> 2);
    p->oam_addr = 0;
    if (step >= 4) {
        unsigned tile = found ? p->sec[n * 4 + 1] : 0xFF;
        unsigned attr = found ? p->sec[n * 4 + 2] : 0;
        unsigned height = (unsigned)sprite_height(p);
        unsigned row = found ? (unsigned)(p->scanline - p->sec[n * 4]) & (height - 1) : 0;
        unsigned table;
        if (attr & 0x80) row ^= height - 1;
        if (height == 16) {
            table = (tile & 1) << 12;
            tile &= 0xFE;
            if (row >= 8) { tile++; row -= 8; }
        } else {
            table = (unsigned)(p->ctrl & 0x08) << 9;
        }
        const uint16_t addr = (uint16_t)(table | (tile << 4) | row);
        if (step == 4) {
            set_bus(m, addr);
        } else if (step == 5) {
            uint8_t b = vread(m, NES_PPU_SPRITE);
            p->spr_lo[n] = (attr & 0x40) ? reverse_bits(b) : b;
            p->spr_attr[n] = (uint8_t)attr;
            p->spr_x[n] = found ? p->sec[n * 4 + 3] : 0xFF;
        } else if (step == 6) {
            set_bus(m, (uint16_t)(addr + 8));
        } else {
            uint8_t b = vread(m, NES_PPU_SPRITE);
            p->spr_hi[n] = (attr & 0x40) ? reverse_bits(b) : b;
        }
    } else if (step == 0) {
        set_bus(m, (uint16_t)(0x2000 | (p->v & 0x0FFF)));
    } else if (step == 2) {
        set_bus(m, (uint16_t)(0x23C0 | (p->v & 0x0C00) | ((p->v >> 4) & 0x38) | ((p->v >> 2) & 7)));
    } else {
        vread(m, NES_PPU_SPRITE);
    }
    if (p->dot == 320) {
        p->spr_count = (uint8_t)(p->sec_index >> 2);
        p->zero_line = p->zero_next;
        nes_ppu_build_sprites(p);
    }
}

/* ------------------------------------------------------------------ pixels */
static void output_pixel(NESMachine *m)
{
    NESPpu *p = &m->ppu;
    const int x = p->dot - 1, y = p->scanline;
    unsigned index = 0;

    if (p->rendering) {
        unsigned bg = 0, spr = 0;
        if ((p->mask & 0x08) && (x >= 8 || (p->mask & 0x02))) {
            const unsigned bit = 15u - p->x;
            bg = ((p->bg_lo >> bit) & 1) | (((p->bg_hi >> bit) & 1) << 1);
            if (bg) index = bg | (((p->at_lo >> bit) & 1) << 2) | (((p->at_hi >> bit) & 1) << 3);
        }
        /* No sprites on line 0: nothing was evaluated for it. */
        if ((p->mask & 0x10) && (x >= 8 || (p->mask & 0x04)) && y > 0) spr = p->spr_line[x];
        if (spr) {
            if ((spr & 64) && bg && x != 255) p->status |= 0x40;
            if (!bg || !(spr & 32)) index = spr & 31;
        }
    } else if ((p->v & 0x3F00) == 0x3F00) {
        index = p->v & 0x1F;                    /* forced blank shows the addressed colour */
        if ((index & 0x13) == 0x10) index &= 0x0F;
    }

    uint16_t c = (uint16_t)((p->palette[index] & ((p->mask & 1) ? 0x30 : 0x3F)) | ((p->mask & 0xE0) << 1));
    /* The 2C07 blanks the top line and two pixels at each side. */
    if (m->region == NES_REGION_PAL && (y == 0 || x < 2 || x >= 254)) c = 0x0F;
    m->fb[y * NES_SCREEN_W + x] = c;
}

/* ---------------------------------------------------------------- the beam */
static void render_line(NESMachine *m, int pre)
{
    NESPpu *p = &m->ppu;
    const int dot = p->dot;

    if (pre && dot == 1) { p->status &= 0x1F; p->warm = 1; }
    if (!pre && dot >= 1 && dot <= 256) output_pixel(m);
    if (!p->rendering) return;

    /* The idle dot leaves the next background pattern address on the bus, which
     * matters to mappers that watch A12 (MMC3). A frame that skipped a dot has
     * the last nametable fetch in its place. */
    if (dot == 0 && !pre && !(p->scanline == 0 && !p->odd && m->region == NES_REGION_NTSC))
        set_bus(m, (uint16_t)(((p->ctrl & 0x10) << 8) | (p->nt_byte << 4) | ((p->v >> 12) & 7)));

    if ((dot >= 1 && dot <= 256) || (dot >= 321 && dot <= 336)) {
        bg_fetch(m);
        p->bg_lo <<= 1; p->bg_hi <<= 1; p->at_lo <<= 1; p->at_hi <<= 1;
        if (!(dot & 7)) reload_shifters(p);
    } else if (dot >= 337) {                    /* two more nametable fetches */
        if (dot & 1) set_bus(m, (uint16_t)(0x2000 | (p->v & 0x0FFF)));
        else p->nt_byte = vread(m, NES_PPU_BG);
    }

    if (!pre && dot >= 1 && dot <= 256) {
        if (dot == 1) { p->sec_index = p->copy = p->eval_done = p->zero_next = 0; }
        if (dot <= 64) {
            p->oam_latch = 0xFF;
            if (!(dot & 1)) p->sec[(dot >> 1) - 1] = 0xFF;
        } else {
            evaluate(m);
        }
    }
    if (dot == 256) inc_y(p);
    if (dot >= 257 && dot <= 320) {
        if (dot == 257) {
            p->v = (uint16_t)((p->v & ~0x041F) | (p->t & 0x041F));
            if (pre) p->sec_index = p->zero_next = 0;       /* nothing for line 0 */
        }
        sprite_fetch(m);
    }
    if (pre && dot >= 280 && dot <= 304) p->v = (uint16_t)((p->v & ~0x7BE0) | (p->t & 0x7BE0));
}

void nes_ppu_tick(NESMachine *m)
{
    NESPpu *p = &m->ppu;
    const int pre = pre_line(m);

    if (++p->dot > 340) {
        p->dot = 0;
        if (++p->scanline > pre) p->scanline = 0;
    }
    if (p->scanline == 0 && p->dot == 0) {
        p->frame_phase = (uint8_t)((p->dots * (m->region == NES_REGION_NTSC ? 8u : 10u)) % 12u);
        p->odd ^= 1;
        p->frames++;
    }
    p->dots++;

    if (p->v_delay && --p->v_delay == 0) {
        p->v = p->v_next;
        if (!drawing(m)) set_bus(m, p->v);
    }

    if (p->scanline < 240) {
        render_line(m, 0);
    } else if (p->scanline == pre) {
        render_line(m, 1);
        if (p->dot == 339 && p->odd && p->rendering && m->region == NES_REGION_NTSC) {
            p->dot = 340;
            p->nt_byte = vread(m, NES_PPU_BG);      /* MMC5 counts this fetch */
        }
    } else {
        if (p->scanline == 240 && p->dot == 0) {
            p->frame_done = 1;
            p->done_phase = p->frame_phase;
            m->frames++;
            set_bus(m, p->v);
        }
        if (p->scanline == m->timing->vbl_line && p->dot == 1) {
            if (!p->suppress_vbl) p->status |= 0x80;
            p->suppress_vbl = 0;
        }
    }

    const uint8_t on = (p->mask & 0x18) != 0;
    if (on != p->rendering) {
        p->rendering = on;
        if (!on && (p->scanline < 240 || p->scanline == pre)) set_bus(m, p->v);
    }
}

/* --------------------------------------------------------------- registers */
static void refresh(NESPpu *p, uint8_t value, uint8_t bits)
{
    p->latch = (uint8_t)((p->latch & ~bits) | (value & bits));
    for (int i = 0; i < 8; i++)
        if (bits & (1 << i)) p->latch_stamp[i] = p->frames;
}

static void decay(NESPpu *p)
{
    for (int i = 0; i < 8; i++)
        if (p->frames - p->latch_stamp[i] > OPEN_BUS_FRAMES) p->latch &= (uint8_t)~(1 << i);
}

static uint8_t *palette_entry(NESPpu *p, unsigned addr)
{
    addr &= 0x1F;
    if ((addr & 0x13) == 0x10) addr &= 0x0F;
    return &p->palette[addr];
}

/* v advances after a $2007 access; while drawing it bumps both scroll counters. */
static void advance_v(NESMachine *m)
{
    NESPpu *p = &m->ppu;
    if (drawing(m)) {
        inc_x(p);
        inc_y(p);
    } else {
        p->v = (uint16_t)((p->v + ((p->ctrl & 0x04) ? 32 : 1)) & 0x7FFF);
        set_bus(m, p->v);
    }
}

uint8_t nes_ppu_read(NESMachine *m, uint16_t addr)
{
    NESPpu *p = &m->ppu;
    decay(p);
    switch (addr & 7) {
    case 2: {
        const uint8_t v = (uint8_t)((p->status & 0xE0) | (p->latch & 0x1F));
        if (p->scanline == m->timing->vbl_line && p->dot == 0) p->suppress_vbl = 1;
        p->status &= 0x7F;
        p->w = 0;
        refresh(p, v, 0xE0);
        return v;
    }
    case 4: {
        uint8_t v;
        if (drawing(m) && p->scanline < 240) {
            /* What the sprite hardware is reading at this moment. */
            if (p->dot >= 257 && p->dot <= 320) v = p->sec[(((p->dot - 257) >> 3) * 4 + 3) & 31];
            else v = p->oam_latch;
        } else {
            v = p->oam[p->oam_addr];
            if ((p->oam_addr & 3) == 2) v &= 0xE3;
        }
        refresh(p, v, 0xFF);
        return v;
    }
    case 7: {
        uint8_t v;
        const uint16_t a = p->v & 0x3FFF;
        set_bus(m, a);
        if (a >= 0x3F00) {
            v = (uint8_t)((*palette_entry(p, a) & ((p->mask & 1) ? 0x30 : 0x3F)) | (p->latch & 0xC0));
            p->read_buffer = vread(m, NES_PPU_CPU);     /* the nametable underneath */
            refresh(p, v, 0x3F);
        } else {
            v = p->read_buffer;
            p->read_buffer = vread(m, NES_PPU_CPU);
            refresh(p, v, 0xFF);
        }
        advance_v(m);
        return v;
    }
    default:
        return p->latch;
    }
}

void nes_ppu_write(NESMachine *m, uint16_t addr, uint8_t value)
{
    NESPpu *p = &m->ppu;
    decay(p);
    refresh(p, value, 0xFF);
    switch (addr & 7) {
    case 0:
        if (!p->warm) break;
        p->ctrl = value;
        p->t = (uint16_t)((p->t & ~0x0C00) | ((value & 3) << 10));
        break;
    case 1:
        if (p->warm) p->mask = value;
        break;
    case 3:
        p->oam_addr = value;
        break;
    case 4:
        if (drawing(m)) p->oam_addr = (uint8_t)(p->oam_addr + 4);
        else p->oam[p->oam_addr++] = value;
        break;
    case 5:
        if (!p->warm) break;
        if (!p->w) {
            p->t = (uint16_t)((p->t & ~0x001F) | (value >> 3));
            p->x = value & 7;
        } else {
            p->t = (uint16_t)((p->t & ~0x73E0) | ((value & 7) << 12) | ((value & 0xF8) << 2));
        }
        p->w ^= 1;
        break;
    case 6:
        if (!p->warm) break;
        if (!p->w) {
            p->t = (uint16_t)((p->t & 0x00FF) | ((value & 0x3F) << 8));
        } else {
            p->t = (uint16_t)((p->t & 0x7F00) | value);
            p->v_next = p->t;
            p->v_delay = 3;
        }
        p->w ^= 1;
        break;
    case 7: {
        const uint16_t a = p->v & 0x3FFF;
        set_bus(m, a);
        if (a >= 0x3F00) *palette_entry(p, a) = value & 0x3F;
        else if (m->has_cart) m->cart.ops->ppu_write(&m->cart, a, value,
                                 NES_PPU_CPU | ((p->ctrl & 0x20) ? NES_PPU_TALL : 0));
        advance_v(m);
        break;
    }
    default:
        break;
    }
}

void nes_ppu_power(NESMachine *m)
{
    NESPpu *p = &m->ppu;
    memset(p, 0, sizeof *p);
    memcpy(p->palette, power_palette, sizeof p->palette);
    memset(p->oam, 0, sizeof p->oam);
    p->scanline = (int16_t)pre_line(m);
    p->dot = 340;
    /* A cold-started NES-001 also ignores early register writes; a Famicom does
     * not, and some homebrew relies on that, so only reset has the warm-up. */
    p->warm = 1;
}

void nes_ppu_reset(NESMachine *m)
{
    NESPpu *p = &m->ppu;
    p->ctrl = p->mask = 0;
    p->w = p->x = 0;
    p->t = 0;
    p->v_delay = 0;
    p->read_buffer = 0;
    p->rendering = 0;
    p->warm = 0;
}

/* ------------------------------------------------------------------- debug */
uint8_t nes_debug_ppu_peek(const NESMachine *m, uint16_t addr)
{
    addr &= 0x3FFF;
    if (addr >= 0x3F00) {
        unsigned i = addr & 0x1F;
        if ((i & 0x13) == 0x10) i &= 0x0F;
        return m->ppu.palette[i];
    }
    if (!m->has_cart) return 0;
    if (m->cart.ops->ppu_peek) return m->cart.ops->ppu_peek(&m->cart, addr);
    if (addr < 0x2000) return m->cart.chr[m->cart.chr_map[addr >> 10] + (addr & 0x3FF)];
    return m->cart.vram[m->cart.nt_map[(addr >> 10) & 3] + (addr & 0x3FF)];
}

uint16_t nes_debug_nametable(const NESMachine *m) { return (uint16_t)(0x2000 | (m->ppu.t & 0x0C00)); }
uint8_t nes_debug_oam(const NESMachine *m, uint8_t index) { return m->ppu.oam[index]; }
