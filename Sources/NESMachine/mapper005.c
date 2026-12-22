/* mapper005.c - MMC5 (ExROM). Everything but its sound channels: their
 * registers are accepted and ignored.
 *
 * The chip has no scanline input. It watches the PPU bus: three reads in a row
 * from one nametable address mark the start of a line, and three CPU cycles
 * without a read mean the frame is over. The vertical split and the extended
 * attributes likewise follow the order of the background fetches. */
#include "nes_internal.h"

#define R (c->reg.mmc5)

/* ------------------------------------------------------------------ PRG */
/* Offset of the 8K RAM page selected by a bank register, or -1 if none. */
static int ram_page(const NESCart *c, unsigned v)
{
    if (!c->prg_ram_size) return -1;
    /* 16K boards are two 8K chips, picked by bit 2. */
    const unsigned bank = c->prg_ram_size == 0x4000 ? (v >> 2) & 1 : v & 7;
    return (int)((bank * 0x2000) % c->prg_ram_size);
}

static void set_page(NESCart *c, int slot, unsigned v, int rom)
{
    if (rom) {
        nes_cart_prg8(c, slot, (int)(v & 0x7F));
        return;
    }
    const int at = ram_page(c, v);
    R.ram_slot |= (uint8_t)(1 << slot);
    c->prg_map[slot] = at < 0 ? 0 : (uint32_t)at;
}

static void apply(NESCart *c)
{
    const uint8_t *p = R.prg;                       /* $5114-$5117 */
    R.ram_slot = 0;
    switch (R.prg_mode & 3) {
    case 0:
        for (int i = 0; i < 4; i++) set_page(c, i, (p[3] & ~3u) | (unsigned)i, 1);
        break;
    case 1:
        for (int i = 0; i < 2; i++) set_page(c, i, (p[1] & ~1u) | (unsigned)i, p[1] >> 7);
        for (int i = 0; i < 2; i++) set_page(c, 2 + i, (p[3] & ~1u) | (unsigned)i, 1);
        break;
    case 2:
        for (int i = 0; i < 2; i++) set_page(c, i, (p[1] & ~1u) | (unsigned)i, p[1] >> 7);
        set_page(c, 2, p[2], p[2] >> 7);
        set_page(c, 3, p[3], 1);
        break;
    default:
        for (int i = 0; i < 3; i++) set_page(c, i, p[i], p[i] >> 7);
        set_page(c, 3, p[3], 1);
        break;
    }
    const int at = ram_page(c, R.ram_bank);
    c->ram_map = at < 0 ? 0 : (uint32_t)at;
    /* The nametables in console RAM, for whoever reads nt_map. */
    for (int i = 0; i < 4; i++) c->nt_map[i] = ((R.nt_map >> (i * 2)) & 3) == 1 ? 0x400 : 0;
}

static int writable(const NESCart *c) { return R.protect1 == 2 && R.protect2 == 1; }

static void ram_store(NESCart *c, uint32_t at, uint8_t value)
{
    if (!writable(c) || !c->prg_ram_size) return;
    at %= c->prg_ram_size;
    if (c->prg_ram[at] != value && c->battery_size && at - c->battery_offset < c->battery_size)
        c->battery_dirty = 1;
    c->prg_ram[at] = value;
}

/* -------------------------------------------------------------- CPU side */
static uint8_t peek_open(const NESCart *c, uint16_t addr, uint8_t open_bus)
{
    if (addr >= 0x8000) {
        const unsigned slot = (addr >> 13) & 3;
        const uint32_t at = c->prg_map[slot] + (addr & 0x1FFF);
        if (!(R.ram_slot & (1 << slot))) return c->prg[at];
        return c->prg_ram_size ? c->prg_ram[at % c->prg_ram_size] : open_bus;
    }
    if (addr >= 0x6000)
        return c->prg_ram_size ? c->prg_ram[(c->ram_map + (addr & 0x1FFF)) % c->prg_ram_size] : open_bus;
    if (addr >= 0x5C00) return (R.exram_mode & 2) ? R.exram[addr & 0x3FF] : open_bus;
    switch (addr) {
    case 0x5015: return 0;
    case 0x5204:
        return (uint8_t)((R.irq_pending << 7) | (R.in_frame << 6) | (open_bus & 0x3F));
    case 0x5205: return (uint8_t)(R.mult_a * R.mult_b);
    case 0x5206: return (uint8_t)((R.mult_a * R.mult_b) >> 8);
    default: return open_bus;
    }
}

static uint8_t peek(const NESCart *c, uint16_t addr) { return peek_open(c, addr, 0); }

static void leave_frame(NESCart *c)
{
    R.in_frame = R.detect = R.matches = 0;
    R.last_addr = 0;
}

static uint8_t read(NESCart *c, uint16_t addr, uint8_t open_bus)
{
    const uint8_t v = peek_open(c, addr, open_bus);
    if (addr == 0x5204) {
        R.irq_pending = 0;
        c->irq = 0;
    } else if (addr == 0xFFFA || addr == 0xFFFB) {      /* the NMI vector: vblank */
        leave_frame(c);
        R.irq_pending = 0;
        c->irq = 0;
    }
    return v;
}

static void write(NESCart *c, uint16_t addr, uint8_t value, uint64_t cycle)
{
    (void)cycle;
    if (addr >= 0x8000) {
        const unsigned slot = (addr >> 13) & 3;
        if (R.ram_slot & (1 << slot)) ram_store(c, c->prg_map[slot] + (addr & 0x1FFF), value);
        return;
    }
    if (addr >= 0x6000) { ram_store(c, c->ram_map + (addr & 0x1FFF), value); return; }
    if (addr >= 0x5C00) {
        /* Modes 0 and 1 are for the PPU: outside the frame a write stores 0. */
        if (R.exram_mode == 2) R.exram[addr & 0x3FF] = value;
        else if (R.exram_mode < 2) R.exram[addr & 0x3FF] = R.in_frame ? value : 0;
        return;
    }
    if (addr >= 0x5120 && addr <= 0x512B) {
        const int i = addr - 0x5120;
        R.chr[i] = (uint16_t)(value | (R.chr_high << 8));
        R.chr_last_b = i >= 8;
        return;
    }
    if (addr >= 0x5113 && addr <= 0x5117) {
        if (addr == 0x5113) R.ram_bank = value & 0x7F;
        else R.prg[addr - 0x5114] = value;
        apply(c);
        return;
    }
    switch (addr) {
    case 0x5100: R.prg_mode = value & 3; apply(c); break;
    case 0x5101: R.chr_mode = value & 3; break;
    case 0x5102: R.protect1 = value & 3; break;
    case 0x5103: R.protect2 = value & 3; break;
    case 0x5104: R.exram_mode = value & 3; break;
    case 0x5105: R.nt_map = value; apply(c); break;
    case 0x5106: R.fill_tile = value; break;
    case 0x5107: R.fill_colour = value & 3; break;
    case 0x5130: R.chr_high = value & 3; break;
    case 0x5200: R.split_ctl = value; break;
    case 0x5201: R.split_scroll = value; break;
    case 0x5202: R.split_bank = value; break;
    case 0x5203: R.irq_target = value; break;
    case 0x5204:
        R.irq_enable = value >> 7;
        c->irq = R.irq_enable && R.irq_pending;
        break;
    case 0x5205: R.mult_a = value; break;
    case 0x5206: R.mult_b = value; break;
    default: break;                                     /* sound, and nothing */
    }
}

/* Turning rendering off through $2001 ends the frame at once. */
static void snoop(NESCart *c, uint16_t addr, uint8_t value)
{
    if (addr < 0x4000 && (addr & 7) == 1 && !(value & 0x18)) leave_frame(c);
}

static void cpu_clock(NESCart *c)
{
    if (R.idle < 3 && ++R.idle == 3) leave_frame(c);
}

/* -------------------------------------------------------------- PPU side */
static uint32_t chr_offset(const NESCart *c, uint16_t addr, unsigned flags)
{
    /* With 8x16 sprites the background has its own registers; $2007 then
     * follows whichever set was written last. */
    const int set_b = (flags & NES_PPU_TALL) &&
                      ((flags & NES_PPU_BG) || ((flags & NES_PPU_CPU) && R.chr_last_b));
    const unsigned mode = R.chr_mode & 3;
    const uint32_t size = 0x2000u >> mode;
    const unsigned i = addr / size;
    unsigned reg;
    switch (mode) {
    case 0: reg = set_b ? 11 : 7; break;
    case 1: reg = set_b ? 11 : i * 4 + 3; break;
    case 2: reg = set_b ? 9 + (i & 1) * 2 : i * 2 + 1; break;
    default: reg = set_b ? 8 + (i & 3) : i; break;
    }
    return (uint32_t)((R.chr[reg] * size + (addr & (size - 1))) % c->chr_size);
}

/* What the chip puts at a nametable address. */
static uint8_t nt_value(const NESCart *c, uint16_t addr)
{
    const unsigned src = (R.nt_map >> (((addr >> 10) & 3) * 2)) & 3, at = addr & 0x3FF;
    switch (src) {
    case 0: return c->vram[at];
    case 1: return c->vram[0x400 + at];
    case 2: return R.exram_mode < 2 ? R.exram[at] : 0;
    default: return at >= 0x3C0 ? (uint8_t)(R.fill_colour * 0x55) : R.fill_tile;
    }
}

static uint8_t ppu_peek(const NESCart *c, uint16_t addr)
{
    if (addr < 0x2000) return c->chr[chr_offset(c, addr, 0)];
    return nt_value(c, addr);
}

/* Counts scanlines from the pattern of reads. */
static void watch(NESCart *c, uint16_t addr)
{
    R.idle = 0;
    if (R.detect) {
        R.detect = 0;
        if (!R.in_frame) {
            R.in_frame = 1;
            R.scanline = 0;
            R.irq_pending = 0;
            c->irq = 0;
        } else {
            R.scanline++;
            if (R.irq_target && R.scanline == R.irq_target) {
                R.irq_pending = 1;
                if (R.irq_enable) c->irq = 1;
            }
        }
    }
    if (addr >= 0x2000 && addr == R.last_addr) {
        if (R.matches < 2 && ++R.matches == 2) R.detect = 1;
    } else {
        R.matches = 0;
    }
    R.last_addr = addr;
}

/* One background read: nametable, attribute, or one of the two pattern bytes. */
static uint8_t bg_read(NESCart *c, uint16_t addr, unsigned flags, uint16_t previous)
{
    const int extended = R.exram_mode == 1;
    if (addr < 0x2000) {
        R.after_nt = 0;
        uint32_t at;
        if (R.in_split)
            at = (uint32_t)((R.split_bank * 0x1000u + ((addr & 0x0FF8u) | (R.split_y & 7u))) % c->chr_size);
        else if (extended)
            at = (uint32_t)((((R.ex_byte & 0x3Fu) | ((unsigned)R.chr_high << 6)) * 0x1000u + (addr & 0x0FFF)) %
                            c->chr_size);
        else
            at = chr_offset(c, addr, flags);
        if (addr & 8) R.column++;               /* the tile is complete */
        return c->chr[at];
    }

    if (R.after_nt && (addr & 0x3FF) >= 0x3C0 && addr != previous) {    /* attribute */
        R.after_nt = 0;
        if (R.in_split) {
            const unsigned col = R.column & 31u, row = R.split_y >> 3;
            const unsigned a = R.exram[0x3C0 + (row >> 2) * 8 + (col >> 2)];
            return (uint8_t)(((a >> (((row & 2) << 1) | (col & 2))) & 3) * 0x55);
        }
        if (extended) return (uint8_t)((R.ex_byte >> 6) * 0x55);
        return nt_value(c, addr);
    }

    R.after_nt = 1;
    if (R.after_sprites) {                      /* the first tile of a new line */
        R.after_sprites = 0;
        R.column = 0;
        R.split_line = R.in_frame ? (uint8_t)(R.scanline + 1) : 0;
    }
    R.in_split = 0;
    if ((R.split_ctl & 0x80) && R.exram_mode < 2) {
        const unsigned col = R.column & 31u, edge = R.split_ctl & 0x1Fu;
        if ((R.split_ctl & 0x40) ? col >= edge : col < edge) {
            unsigned y = (unsigned)R.split_scroll + R.split_line;
            y = R.split_scroll < 240 ? y % 240 : y & 0xFF;
            R.in_split = 1;
            R.split_y = (uint8_t)y;
            return R.exram[((y >> 3) * 32 + col) & 0x3FF];
        }
    }
    if (extended) R.ex_byte = R.exram[addr & 0x3FF];
    return nt_value(c, addr);
}

static uint8_t ppu_read(NESCart *c, uint16_t addr, unsigned flags)
{
    if (flags & NES_PPU_CPU)                     /* $2007: not a fetch */
        return addr < 0x2000 ? c->chr[chr_offset(c, addr, flags)] : nt_value(c, addr);
    const uint16_t previous = R.last_addr;
    watch(c, addr);
    if (flags & NES_PPU_BG) return bg_read(c, addr, flags, previous);
    R.after_sprites = 1;
    R.after_nt = R.in_split = 0;
    if (addr < 0x2000) return c->chr[chr_offset(c, addr, flags)];
    return nt_value(c, addr);
}

static void ppu_write(NESCart *c, uint16_t addr, uint8_t value, unsigned flags)
{
    if (addr < 0x2000) {
        if (c->chr_writable) c->chr[chr_offset(c, addr, flags)] = value;
        return;
    }
    const unsigned src = (R.nt_map >> (((addr >> 10) & 3) * 2)) & 3, at = addr & 0x3FF;
    if (src < 2) c->vram[src * 0x400 + at] = value;
    else if (src == 2 && R.exram_mode < 2) R.exram[at] = value;
}

/* ------------------------------------------------------------------ life */
static void init(NESCart *c)
{
    R.prg_mode = 3;
    R.prg[3] = 0xFF;
    R.mult_a = R.mult_b = 0xFF;
    for (int i = 0; i < 12; i++) R.chr[i] = (uint16_t)(i < 8 ? i : i - 8);
    R.chr_mode = 3;
    R.idle = 3;
    apply(c);
}

static void save(const NESCart *c, ZXW *w)
{
    const uint8_t bytes[] = {
        R.prg_mode, R.chr_mode, R.protect1, R.protect2, R.exram_mode, R.nt_map, R.fill_tile,
        R.fill_colour, R.ram_bank, R.prg[0], R.prg[1], R.prg[2], R.prg[3], R.chr_high, R.chr_last_b,
        R.mult_a, R.mult_b, R.split_ctl, R.split_scroll, R.split_bank, R.irq_target, R.irq_enable,
        R.irq_pending, R.in_frame, R.scanline, R.detect, R.matches, R.idle, R.after_sprites, R.column,
        R.split_line, R.split_y, R.in_split, R.ex_byte, R.after_nt };
    zxw_bytes(w, bytes, sizeof bytes);
    for (int i = 0; i < 12; i++) zxw_u16(w, R.chr[i]);
    zxw_u16(w, R.last_addr);
    zxw_bytes(w, R.exram, sizeof R.exram);
}

static int load(NESCart *c, ZXR *r)
{
    static const uint8_t mask[] = {
        3, 3, 3, 3, 3, 0xFF, 0xFF,
        3, 0x7F, 0xFF, 0xFF, 0xFF, 0xFF, 3, 1,
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 1,
        1, 1, 0xFF, 1, 3, 3, 1, 0xFF,
        0xFF, 0xFF, 1, 0xFF, 1 };
    uint8_t *const dst[] = {
        &R.prg_mode, &R.chr_mode, &R.protect1, &R.protect2, &R.exram_mode, &R.nt_map, &R.fill_tile,
        &R.fill_colour, &R.ram_bank, &R.prg[0], &R.prg[1], &R.prg[2], &R.prg[3], &R.chr_high, &R.chr_last_b,
        &R.mult_a, &R.mult_b, &R.split_ctl, &R.split_scroll, &R.split_bank, &R.irq_target, &R.irq_enable,
        &R.irq_pending, &R.in_frame, &R.scanline, &R.detect, &R.matches, &R.idle, &R.after_sprites, &R.column,
        &R.split_line, &R.split_y, &R.in_split, &R.ex_byte, &R.after_nt };
    for (size_t i = 0; i < sizeof mask; i++) *dst[i] = (uint8_t)(zxr_u8(r) & mask[i]);
    for (int i = 0; i < 12; i++) R.chr[i] = (uint16_t)(zxr_u16(r) & 0x3FF);
    R.last_addr = (uint16_t)(zxr_u16(r) & 0x3FFF);
    zxr_bytes(r, R.exram, sizeof R.exram);
    if (r->bad) return 0;
    c->irq = R.irq_enable && R.irq_pending;
    apply(c);
    return 1;
}

const NESMapperOps nes_mapper005 = {
    .mapper = 5, .init = init, .cpu_read = read, .cpu_peek = peek, .cpu_write = write,
    .cpu_snoop = snoop, .ppu_read = ppu_read, .ppu_write = ppu_write, .cpu_clock = cpu_clock,
    .save = save, .load = load, .ppu_peek = ppu_peek
};
