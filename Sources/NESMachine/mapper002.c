/* mapper002.c - UxROM: 16K PRG bank at $8000, last bank fixed at $C000. */
#include "nes_internal.h"

static void apply(NESCart *c)
{
    nes_cart_prg16(c, 0, c->reg.simple.latch);
    nes_cart_prg16(c, 1, -1);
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

const NESMapperOps nes_mapper002 = {
    .mapper = 2, .init = apply, .cpu_read = nes_cart_cpu_read, .cpu_peek = nes_cart_cpu_peek,
    .cpu_write = write, .ppu_read = nes_cart_ppu_read, .ppu_write = nes_cart_ppu_write,
    .save = save, .load = load
};
