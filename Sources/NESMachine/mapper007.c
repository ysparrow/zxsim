/* mapper007.c - AxROM: 32K PRG bank, one-screen mirroring select. */
#include "nes_internal.h"

static void apply(NESCart *c)
{
    nes_cart_prg32(c, c->reg.simple.latch & 0x0F);
    nes_cart_mirror(c, (c->reg.simple.latch & 0x10) ? NES_MIRROR_B : NES_MIRROR_A);
}

static void write(NESCart *c, uint16_t addr, uint8_t value, uint64_t cycle)
{
    if (addr < 0x8000) { nes_cart_cpu_write(c, addr, value, cycle); return; }
    /* NES 2.0 submapper 2: the ROM drives the bus too, and zeroes win. */
    if (c->info.submapper == 2) value &= nes_cart_cpu_peek(c, addr);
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

const NESMapperOps nes_mapper007 = {
    .mapper = 7, .init = apply, .cpu_read = nes_cart_cpu_read, .cpu_peek = nes_cart_cpu_peek,
    .cpu_write = write, .ppu_read = nes_cart_ppu_read, .ppu_write = nes_cart_ppu_write,
    .save = save, .load = load
};
