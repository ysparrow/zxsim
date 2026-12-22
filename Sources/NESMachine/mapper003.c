/* mapper003.c - CNROM: 8K CHR bank. No bus conflicts. */
#include "nes_internal.h"

static void apply(NESCart *c)
{
    nes_cart_chr8(c, c->reg.simple.latch);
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

const NESMapperOps nes_mapper003 = {
    3, apply, NULL, nes_cart_cpu_read, nes_cart_cpu_peek, write, NULL, NULL,
    nes_cart_ppu_read, nes_cart_ppu_write, NULL, save, load
};
