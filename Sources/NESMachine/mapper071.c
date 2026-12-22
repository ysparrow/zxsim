/* mapper071.c - Camerica/Codemasters: 16K PRG bank at $8000 (written at
 * $C000-$FFFF), last bank fixed. Fire Hawk (submapper 1) also selects the
 * one-screen nametable with bit 4 of $8000-$9FFF; an iNES header cannot say
 * which board it is, so there only $9000-$9FFF (what that game uses) does. */
#include "nes_internal.h"

static void apply(NESCart *c)
{
    nes_cart_prg16(c, 0, c->reg.simple.latch & 0x0F);
    nes_cart_prg16(c, 1, -1);
    /* extra: 0 = header mirroring, else 1 + screen */
    if (c->reg.simple.extra) nes_cart_mirror(c, c->reg.simple.extra == 2 ? NES_MIRROR_B : NES_MIRROR_A);
}

static void write(NESCart *c, uint16_t addr, uint8_t value, uint64_t cycle)
{
    if (addr < 0x8000) { nes_cart_cpu_write(c, addr, value, cycle); return; }
    if (addr >= 0xC000) {
        c->reg.simple.latch = value;
    } else if (addr < 0xA000 && (c->info.submapper == 1 || addr >= 0x9000)) {
        c->reg.simple.extra = (value & 0x10) ? 2 : 1;
    }
    apply(c);
}

static void save(const NESCart *c, ZXW *w)
{
    zxw_u8(w, c->reg.simple.latch);
    zxw_u8(w, c->reg.simple.extra);
}
static int load(NESCart *c, ZXR *r)
{
    c->reg.simple.latch = (uint8_t)zxr_u8(r);
    c->reg.simple.extra = (uint8_t)(zxr_u8(r) % 3);
    if (r->bad) return 0;
    if (!c->reg.simple.extra) nes_cart_mirror(c, (NESMirroring)c->header_mirroring);
    apply(c);
    return 1;
}

const NESMapperOps nes_mapper071 = {
    .mapper = 71, .init = apply, .cpu_read = nes_cart_cpu_read, .cpu_peek = nes_cart_cpu_peek,
    .cpu_write = write, .ppu_read = nes_cart_ppu_read, .ppu_write = nes_cart_ppu_write,
    .save = save, .load = load
};
