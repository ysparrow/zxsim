/* mapper069.c - Sunsoft FME-7 / 5A / 5B. The 5B's sound channels are not
 * emulated: writes to $C000-$FFFF are ignored. */
#include "nes_internal.h"

static void apply(NESCart *c)
{
    for (int i = 0; i < 8; i++) nes_cart_chr1(c, i, c->reg.fme7.chr[i]);
    for (int i = 0; i < 3; i++) nes_cart_prg8(c, i, c->reg.fme7.prg[1 + i] & 0x3F);
    nes_cart_prg8(c, 3, -1);
    static const NESMirroring mirror[4] = { NES_MIRROR_V, NES_MIRROR_H, NES_MIRROR_A, NES_MIRROR_B };
    nes_cart_mirror(c, mirror[c->reg.fme7.mirror & 3]);
    c->ram_map = c->prg_ram_size ? ((uint32_t)(c->reg.fme7.prg[0] & 0x3F) * 0x2000) % c->prg_ram_size : 0;
}

static void init(NESCart *c)
{
    for (int i = 0; i < 8; i++) c->reg.fme7.chr[i] = (uint8_t)i;
    for (int i = 0; i < 4; i++) c->reg.fme7.prg[i] = (uint8_t)(i ? i - 1 : 0);
    c->reg.fme7.mirror = c->header_mirroring == NES_MIRROR_H;
    apply(c);
}

/* $6000-$7FFF: PRG ROM, or RAM (bit 6) which needs enabling (bit 7). */
static uint8_t peek6000(const NESCart *c, uint16_t addr, uint8_t open_bus)
{
    const uint8_t v = c->reg.fme7.prg[0];
    if (v & 0x40) {
        if (!(v & 0x80) || !c->prg_ram_size) return open_bus;
        return c->prg_ram[(c->ram_map + (addr & 0x1FFF)) % c->prg_ram_size];
    }
    return c->prg[(uint32_t)(v & 0x3F) % (c->prg_size / 0x2000) * 0x2000 + (addr & 0x1FFF)];
}

static uint8_t read(NESCart *c, uint16_t addr, uint8_t open_bus)
{
    if (addr >= 0x6000 && addr < 0x8000) return peek6000(c, addr, open_bus);
    return nes_cart_cpu_read(c, addr, open_bus);
}

static uint8_t peek(const NESCart *c, uint16_t addr)
{
    if (addr >= 0x6000 && addr < 0x8000) return peek6000(c, addr, 0);
    return nes_cart_cpu_peek(c, addr);
}

static void write(NESCart *c, uint16_t addr, uint8_t value, uint64_t cycle)
{
    if (addr < 0x8000) {
        if ((c->reg.fme7.prg[0] & 0xC0) == 0xC0) nes_cart_cpu_write(c, addr, value, cycle);
        return;
    }
    if (addr < 0xA000) { c->reg.fme7.cmd = value & 0x0F; return; }
    if (addr >= 0xC000) return;
    const uint8_t cmd = c->reg.fme7.cmd;
    if (cmd < 8) c->reg.fme7.chr[cmd] = value;
    else if (cmd < 0x0C) c->reg.fme7.prg[cmd - 8] = value;
    else if (cmd == 0x0C) c->reg.fme7.mirror = value & 3;
    else if (cmd == 0x0D) { c->reg.fme7.irq_ctl = value & 0x81; c->irq = 0; }
    else if (cmd == 0x0E) c->reg.fme7.counter = (uint16_t)((c->reg.fme7.counter & 0xFF00) | value);
    else c->reg.fme7.counter = (uint16_t)((c->reg.fme7.counter & 0x00FF) | (value << 8));
    apply(c);
}

static void cpu_clock(NESCart *c)
{
    if (!(c->reg.fme7.irq_ctl & 0x80)) return;
    if (!c->reg.fme7.counter-- && (c->reg.fme7.irq_ctl & 0x01)) c->irq = 1;
}

static void save(const NESCart *c, ZXW *w)
{
    zxw_u8(w, c->reg.fme7.cmd);
    zxw_bytes(w, c->reg.fme7.chr, 8);
    zxw_bytes(w, c->reg.fme7.prg, 4);
    zxw_u8(w, c->reg.fme7.mirror);
    zxw_u8(w, c->reg.fme7.irq_ctl);
    zxw_u16(w, c->reg.fme7.counter);
    zxw_u8(w, c->irq);
}

static int load(NESCart *c, ZXR *r)
{
    c->reg.fme7.cmd = (uint8_t)(zxr_u8(r) & 0x0F);
    zxr_bytes(r, c->reg.fme7.chr, 8);
    zxr_bytes(r, c->reg.fme7.prg, 4);
    c->reg.fme7.mirror = (uint8_t)(zxr_u8(r) & 3);
    c->reg.fme7.irq_ctl = (uint8_t)(zxr_u8(r) & 0x81);
    c->reg.fme7.counter = (uint16_t)zxr_u16(r);
    c->irq = (uint8_t)(zxr_u8(r) & 1);
    if (r->bad) return 0;
    apply(c);
    return 1;
}

const NESMapperOps nes_mapper069 = {
    .mapper = 69, .init = init, .cpu_read = read, .cpu_peek = peek, .cpu_write = write,
    .ppu_read = nes_cart_ppu_read, .ppu_write = nes_cart_ppu_write, .cpu_clock = cpu_clock,
    .save = save, .load = load
};
