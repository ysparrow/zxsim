/* mapper009.c - MMC2 (PxROM, mapper 9) and MMC4 (FxROM, mapper 10). Each half
 * of CHR has two 4K banks; fetching tile $FD or $FE picks one for the fetches
 * that follow. */
#include "nes_internal.h"

static void apply_chr(NESCart *c)
{
    nes_cart_chr4(c, 0, c->reg.mmc2.chr[c->reg.mmc2.latch[0]] & 0x1F);
    nes_cart_chr4(c, 1, c->reg.mmc2.chr[2 + c->reg.mmc2.latch[1]] & 0x1F);
}

static void apply(NESCart *c)
{
    const int bank = c->reg.mmc2.prg & 0x0F;
    if (c->info.mapper == 9) {
        nes_cart_prg8(c, 0, bank);
        nes_cart_prg8(c, 1, -3);
        nes_cart_prg8(c, 2, -2);
        nes_cart_prg8(c, 3, -1);
    } else {
        nes_cart_prg16(c, 0, bank);
        nes_cart_prg16(c, 1, -1);
    }
    nes_cart_mirror(c, (c->reg.mmc2.mirror & 1) ? NES_MIRROR_H : NES_MIRROR_V);
    apply_chr(c);
}

static void init(NESCart *c)
{
    c->reg.mmc2.mirror = c->header_mirroring == NES_MIRROR_H;
    c->reg.mmc2.latch[0] = c->reg.mmc2.latch[1] = 1;
    apply(c);
}

static void write(NESCart *c, uint16_t addr, uint8_t value, uint64_t cycle)
{
    if (addr < 0x8000) { nes_cart_cpu_write(c, addr, value, cycle); return; }
    switch (addr >> 12) {
    case 0xA: c->reg.mmc2.prg = value; break;
    case 0xB: case 0xC: case 0xD: case 0xE: c->reg.mmc2.chr[(addr >> 12) - 0xB] = value; break;
    case 0xF: c->reg.mmc2.mirror = value & 1; break;
    default: return;
    }
    apply(c);
}

static uint8_t ppu_read(NESCart *c, uint16_t addr, unsigned flags)
{
    const uint8_t v = nes_cart_ppu_read(c, addr, flags);
    if (addr >= 0x2000 || (addr & 0x0FC0) != 0x0FC0) return v;
    const int half = addr >> 12;
    /* The MMC2 decodes only the first row of the tile for the left half. */
    const unsigned at = (c->info.mapper == 9 && !half) ? addr & 0x0FFFu : addr & 0x0FF8u;
    if (at == 0x0FD8) c->reg.mmc2.latch[half] = 0;
    else if (at == 0x0FE8) c->reg.mmc2.latch[half] = 1;
    else return v;
    apply_chr(c);
    return v;
}

static void save(const NESCart *c, ZXW *w)
{
    zxw_u8(w, c->reg.mmc2.prg);
    zxw_bytes(w, c->reg.mmc2.chr, 4);
    zxw_u8(w, c->reg.mmc2.mirror);
    zxw_bytes(w, c->reg.mmc2.latch, 2);
}

static int load(NESCart *c, ZXR *r)
{
    c->reg.mmc2.prg = (uint8_t)zxr_u8(r);
    zxr_bytes(r, c->reg.mmc2.chr, 4);
    c->reg.mmc2.mirror = (uint8_t)(zxr_u8(r) & 1);
    zxr_bytes(r, c->reg.mmc2.latch, 2);
    c->reg.mmc2.latch[0] &= 1;
    c->reg.mmc2.latch[1] &= 1;
    if (r->bad) return 0;
    apply(c);
    return 1;
}

#define OPS(n) { \
    .mapper = n, .init = init, .cpu_read = nes_cart_cpu_read, .cpu_peek = nes_cart_cpu_peek, \
    .cpu_write = write, .ppu_read = ppu_read, .ppu_write = nes_cart_ppu_write, \
    .save = save, .load = load }

const NESMapperOps nes_mapper009 = OPS(9);
const NESMapperOps nes_mapper010 = OPS(10);
