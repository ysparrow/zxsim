/* mapper206.c - Namco 108 / DxROM, the MMC3's predecessor: the same eight bank
 * registers with a fixed layout, hard-wired mirroring and no IRQ. Submapper 1
 * has 32K of unbanked PRG. Uses the MMC3 register fields. */
#include "nes_internal.h"

static void apply(NESCart *c)
{
    const uint8_t *r = c->reg.mmc3.r;
    if (c->info.submapper == 1) {
        nes_cart_prg32(c, 0);
    } else {
        nes_cart_prg8(c, 0, r[6] & 0x0F);
        nes_cart_prg8(c, 1, r[7] & 0x0F);
        nes_cart_prg8(c, 2, -2);
        nes_cart_prg8(c, 3, -1);
    }
    for (int i = 0; i < 2; i++) {
        nes_cart_chr1(c, i * 2, r[i] & 0x3E);
        nes_cart_chr1(c, i * 2 + 1, (r[i] & 0x3E) | 1);
    }
    for (int i = 0; i < 4; i++) nes_cart_chr1(c, 4 + i, r[2 + i] & 0x3F);
}

static void init(NESCart *c)
{
    static const uint8_t banks[8] = { 0, 2, 4, 5, 6, 7, 0, 1 };
    memcpy(c->reg.mmc3.r, banks, sizeof banks);
    apply(c);
}

static void write(NESCart *c, uint16_t addr, uint8_t value, uint64_t cycle)
{
    if (addr < 0x8000) { nes_cart_cpu_write(c, addr, value, cycle); return; }
    if (addr >= 0xA000) return;
    if (addr & 1) c->reg.mmc3.r[c->reg.mmc3.select & 7] = value;
    else c->reg.mmc3.select = value;
    apply(c);
}

static void save(const NESCart *c, ZXW *w)
{
    zxw_u8(w, c->reg.mmc3.select);
    zxw_bytes(w, c->reg.mmc3.r, 8);
}
static int load(NESCart *c, ZXR *r)
{
    c->reg.mmc3.select = (uint8_t)zxr_u8(r);
    zxr_bytes(r, c->reg.mmc3.r, 8);
    if (r->bad) return 0;
    apply(c);
    return 1;
}

const NESMapperOps nes_mapper206 = {
    .mapper = 206, .init = init, .cpu_read = nes_cart_cpu_read, .cpu_peek = nes_cart_cpu_peek,
    .cpu_write = write, .ppu_read = nes_cart_ppu_read, .ppu_write = nes_cart_ppu_write,
    .save = save, .load = load
};
