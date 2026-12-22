/* mapper001.c - MMC1 (SxROM). The board is inferred from the sizes:
 *   SNROM  8K CHR, 8K RAM, up to 256K PRG: CHR bit 4 also disables the RAM
 *   SOROM  16K RAM, 8K CHR: CHR bit 3 picks the 8K RAM bank
 *   SZROM  16K RAM, 16K+ CHR ROM: CHR bit 4 picks it
 *   SXROM  32K RAM: CHR bits 2-3
 *   SUROM  512K PRG: CHR bit 4 picks the 256K half
 *   SEROM  (NES 2.0 submapper 5) 32K PRG without banking */
#include "nes_internal.h"

static void apply(NESCart *c)
{
    static const NESMirroring mirror[4] = { NES_MIRROR_A, NES_MIRROR_B, NES_MIRROR_V, NES_MIRROR_H };
    const uint8_t ctl = c->reg.mmc1.control, chr0 = c->reg.mmc1.chr0, prg = c->reg.mmc1.prg;
    nes_cart_mirror(c, mirror[ctl & 3]);

    if (ctl & 0x10) {
        nes_cart_chr4(c, 0, chr0);
        nes_cart_chr4(c, 1, c->reg.mmc1.chr1);
    } else {
        nes_cart_chr8(c, chr0 >> 1);
    }

    const int big = c->prg_size > 0x40000;
    const int outer = big ? chr0 & 0x10 : 0;
    const int count = big ? 16 : (int)(c->prg_size / 0x4000);
    const int bank = prg & 0x0F;
    if (c->info.submapper == 5) {
        nes_cart_prg32(c, 0);
    } else {
        switch ((ctl >> 2) & 3) {
        case 0: case 1:
            nes_cart_prg16(c, 0, outer | (bank & ~1));
            nes_cart_prg16(c, 1, outer | (bank | 1));
            break;
        case 2:
            nes_cart_prg16(c, 0, outer);
            nes_cart_prg16(c, 1, outer | bank);
            break;
        default:
            nes_cart_prg16(c, 0, outer | bank);
            nes_cart_prg16(c, 1, outer | (count - 1));
            break;
        }
    }

    const int snrom = c->chr_size == 0x2000 && !big && c->prg_ram_size <= 0x2000;
    c->ram_enabled = !(prg & 0x10) && !(snrom && (chr0 & 0x10));
    if (c->prg_ram_size > 0x4000) c->ram_map = (uint32_t)((chr0 >> 2) & 3) * 0x2000;
    else if (c->prg_ram_size > 0x2000)
        c->ram_map = (uint32_t)((c->chr_size > 0x2000 ? chr0 >> 4 : chr0 >> 3) & 1) * 0x2000;
}

static void init(NESCart *c)
{
    c->reg.mmc1.control = 0x0C;
    apply(c);
}

static void write(NESCart *c, uint16_t addr, uint8_t value, uint64_t cycle)
{
    if (addr < 0x8000) { nes_cart_cpu_write(c, addr, value, cycle); return; }
    /* Of two writes on consecutive cycles (read-modify-write), only the first counts. */
    const int ignore = c->reg.mmc1.last_write && cycle == c->reg.mmc1.last_write + 1;
    c->reg.mmc1.last_write = cycle;
    if (ignore) return;
    if (value & 0x80) {
        c->reg.mmc1.shift = c->reg.mmc1.count = 0;
        c->reg.mmc1.control |= 0x0C;
        apply(c);
        return;
    }
    c->reg.mmc1.shift |= (uint8_t)((value & 1) << c->reg.mmc1.count);
    if (++c->reg.mmc1.count < 5) return;
    const uint8_t v = c->reg.mmc1.shift;
    c->reg.mmc1.shift = c->reg.mmc1.count = 0;
    switch ((addr >> 13) & 3) {
    case 0: c->reg.mmc1.control = v; break;
    case 1: c->reg.mmc1.chr0 = v; break;
    case 2: c->reg.mmc1.chr1 = v; break;
    default: c->reg.mmc1.prg = v; break;
    }
    apply(c);
}

static void save(const NESCart *c, ZXW *w)
{
    zxw_u8(w, c->reg.mmc1.shift);
    zxw_u8(w, c->reg.mmc1.count);
    zxw_u8(w, c->reg.mmc1.control);
    zxw_u8(w, c->reg.mmc1.chr0);
    zxw_u8(w, c->reg.mmc1.chr1);
    zxw_u8(w, c->reg.mmc1.prg);
    zxw_u64(w, c->reg.mmc1.last_write);
}

static int load(NESCart *c, ZXR *r)
{
    c->reg.mmc1.shift = (uint8_t)(zxr_u8(r) & 0x1F);
    c->reg.mmc1.count = (uint8_t)(zxr_u8(r) % 5);
    c->reg.mmc1.control = (uint8_t)zxr_u8(r);
    c->reg.mmc1.chr0 = (uint8_t)zxr_u8(r);
    c->reg.mmc1.chr1 = (uint8_t)zxr_u8(r);
    c->reg.mmc1.prg = (uint8_t)zxr_u8(r);
    c->reg.mmc1.last_write = zxr_u64(r);
    if (r->bad) return 0;
    apply(c);
    return 1;
}

const NESMapperOps nes_mapper001 = {
    .mapper = 1, .init = init, .cpu_read = nes_cart_cpu_read, .cpu_peek = nes_cart_cpu_peek,
    .cpu_write = write, .ppu_read = nes_cart_ppu_read, .ppu_write = nes_cart_ppu_write,
    .save = save, .load = load
};
