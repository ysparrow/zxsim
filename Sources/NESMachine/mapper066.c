/* mapper066.c - GxROM: 32K PRG bank (bits 4-5), 8K CHR bank (bits 0-1). */
#include "nes_internal.h"

static void apply(NESCart *c)
{
    nes_cart_prg32(c, (c->reg.simple.latch >> 4) & 0x03);
    nes_cart_chr8(c, c->reg.simple.latch & 0x03);
}

static void write(NESCart *c, uint16_t addr, uint8_t value, uint64_t cycle)
{
    if (addr < 0x8000) { nes_cart_cpu_write(c, addr, value, cycle); return; }
    c->reg.simple.latch = value;
    apply(c);
}

static void save(const NESCart *c, ZXW *w) { zxw_u8(w, c->reg.simple.latch); }
static int load(NESCart *c, ZXR *r)
{
    c->reg.simple.latch = (uint8_t)zxr_u8(r);
    if (r->bad) return 0;
    apply(c);
    return 1;
}

const NESMapperOps nes_mapper066 = {
    .mapper = 66, .init = apply, .cpu_read = nes_cart_cpu_read, .cpu_peek = nes_cart_cpu_peek,
    .cpu_write = write, .ppu_read = nes_cart_ppu_read, .ppu_write = nes_cart_ppu_write,
    .save = save, .load = load
};
