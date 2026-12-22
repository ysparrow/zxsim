/* mapper004.c - MMC3 (TxROM), and MMC6 as NES 2.0 submapper 1.
 *
 * The IRQ counter is clocked by rising edges of PPU A12 after it has been low
 * for at least three falling edges of M2. Revision B (Sharp) behaviour unless
 * the header says submapper 4 (NEC, revision A). */
#include "nes_internal.h"

static void apply(NESCart *c)
{
    const uint8_t sel = c->reg.mmc3.select;
    const uint8_t *r = c->reg.mmc3.r;
    const int swap = (sel & 0x40) != 0;
    nes_cart_prg8(c, swap ? 2 : 0, r[6]);
    nes_cart_prg8(c, 1, r[7]);
    nes_cart_prg8(c, swap ? 0 : 2, -2);
    nes_cart_prg8(c, 3, -1);

    const int x = (sel & 0x80) ? 4 : 0;
    for (int i = 0; i < 2; i++) {
        nes_cart_chr1(c, x ^ (i * 2), r[i] & ~1);
        nes_cart_chr1(c, x ^ (i * 2 + 1), r[i] | 1);
    }
    for (int i = 0; i < 4; i++) nes_cart_chr1(c, x ^ (4 + i), r[2 + i]);

    if (c->header_mirroring != NES_MIRROR_FOUR)
        nes_cart_mirror(c, (c->reg.mmc3.mirror & 1) ? NES_MIRROR_H : NES_MIRROR_V);
}

static int is_mmc6(const NESCart *c) { return c->info.submapper == 1; }

static void init(NESCart *c)
{
    static const uint8_t banks[8] = { 0, 2, 4, 5, 6, 7, 0, 1 };
    memcpy(c->reg.mmc3.r, banks, sizeof banks);
    c->reg.mmc3.mirror = c->header_mirroring == NES_MIRROR_H;
    /* Many games never write $A001: RAM starts enabled (not on the MMC6). */
    c->reg.mmc3.protect = is_mmc6(c) ? 0 : 0x80;
    c->reg.mmc3.low = 255;
    apply(c);
}

/* MMC6: 1K of RAM mirrored through $7000-$7FFF, each half with its own bits. */
static uint8_t mmc6_read(const NESCart *c, uint16_t addr, uint8_t open_bus)
{
    const uint8_t p = c->reg.mmc3.protect;
    if (addr < 0x7000 || !(c->reg.mmc3.select & 0x20) || !(p & 0xA0) || !c->prg_ram_size) return open_bus;
    if (!(p & ((addr & 0x200) ? 0x80 : 0x20))) return 0;
    return c->prg_ram[(addr & 0x3FF) % c->prg_ram_size];
}

static void mmc6_write(NESCart *c, uint16_t addr, uint8_t value)
{
    const uint8_t need = (addr & 0x200) ? 0xC0 : 0x30;
    if (addr < 0x7000 || !(c->reg.mmc3.select & 0x20) || (c->reg.mmc3.protect & need) != need ||
        !c->prg_ram_size)
        return;
    const uint32_t at = (addr & 0x3FF) % c->prg_ram_size;
    if (c->prg_ram[at] != value && c->battery_size) c->battery_dirty = 1;
    c->prg_ram[at] = value;
}

static uint8_t peek(const NESCart *c, uint16_t addr)
{
    if (is_mmc6(c) && addr < 0x8000) return addr >= 0x6000 ? mmc6_read(c, addr, 0) : 0;
    return nes_cart_cpu_peek(c, addr);
}

static uint8_t read(NESCart *c, uint16_t addr, uint8_t open_bus)
{
    if (is_mmc6(c) && addr < 0x8000) return mmc6_read(c, addr, open_bus);
    return nes_cart_cpu_read(c, addr, open_bus);
}

static void write(NESCart *c, uint16_t addr, uint8_t value, uint64_t cycle)
{
    if (addr < 0x8000) {
        if (is_mmc6(c)) mmc6_write(c, addr, value);
        else nes_cart_cpu_write(c, addr, value, cycle);
        return;
    }
    switch (addr & 0xE001) {
    case 0x8000:
        c->reg.mmc3.select = value;
        if (is_mmc6(c) && !(value & 0x20)) c->reg.mmc3.protect = 0;
        apply(c);
        break;
    case 0x8001:
        c->reg.mmc3.r[c->reg.mmc3.select & 7] = value;
        apply(c);
        break;
    case 0xA000:
        c->reg.mmc3.mirror = value & 1;
        apply(c);
        break;
    case 0xA001:
        if (is_mmc6(c)) {
            if (c->reg.mmc3.select & 0x20) c->reg.mmc3.protect = value & 0xF0;
        } else {
            c->reg.mmc3.protect = value & 0xC0;
            c->ram_enabled = (value & 0x80) != 0;
            c->ram_writable = !(value & 0x40);
        }
        break;
    case 0xC000: c->reg.mmc3.latch = value; break;
    case 0xC001: c->reg.mmc3.counter = 0; c->reg.mmc3.reload = 1; break;
    case 0xE000: c->reg.mmc3.enable = 0; c->irq = 0; break;
    case 0xE001: c->reg.mmc3.enable = 1; break;
    }
}

static void clock_counter(NESCart *c)
{
    const uint8_t old = c->reg.mmc3.counter, forced = c->reg.mmc3.reload;
    c->reg.mmc3.counter = (!old || forced) ? c->reg.mmc3.latch : (uint8_t)(old - 1);
    c->reg.mmc3.reload = 0;
    /* Revision A only raises the IRQ on arriving at zero, not on staying there. */
    if (!c->reg.mmc3.counter && c->reg.mmc3.enable && (c->info.submapper != 4 || old || forced))
        c->irq = 1;
}

static void ppu_addr(NESCart *c, uint16_t addr, uint64_t dot)
{
    (void)dot;
    const uint8_t a12 = (addr >> 12) & 1;
    if (a12 == c->reg.mmc3.a12) return;
    c->reg.mmc3.a12 = a12;
    if (a12 && c->reg.mmc3.low >= 3) clock_counter(c);
    c->reg.mmc3.low = 0;
}

static void cpu_clock(NESCart *c)
{
    if (!c->reg.mmc3.a12 && c->reg.mmc3.low < 255) c->reg.mmc3.low++;
}

static void save(const NESCart *c, ZXW *w)
{
    zxw_u8(w, c->reg.mmc3.select);
    zxw_bytes(w, c->reg.mmc3.r, 8);
    zxw_u8(w, c->reg.mmc3.mirror);
    zxw_u8(w, c->reg.mmc3.protect);
    zxw_u8(w, c->reg.mmc3.latch);
    zxw_u8(w, c->reg.mmc3.counter);
    zxw_u8(w, c->reg.mmc3.reload);
    zxw_u8(w, c->reg.mmc3.enable);
    zxw_u8(w, c->reg.mmc3.a12);
    zxw_u8(w, c->reg.mmc3.low);
    zxw_u8(w, c->irq);
}

static int load(NESCart *c, ZXR *r)
{
    c->reg.mmc3.select = (uint8_t)zxr_u8(r);
    zxr_bytes(r, c->reg.mmc3.r, 8);
    c->reg.mmc3.mirror = (uint8_t)(zxr_u8(r) & 1);
    c->reg.mmc3.protect = (uint8_t)(zxr_u8(r) & 0xF0);
    c->reg.mmc3.latch = (uint8_t)zxr_u8(r);
    c->reg.mmc3.counter = (uint8_t)zxr_u8(r);
    c->reg.mmc3.reload = (uint8_t)(zxr_u8(r) & 1);
    c->reg.mmc3.enable = (uint8_t)(zxr_u8(r) & 1);
    c->reg.mmc3.a12 = (uint8_t)(zxr_u8(r) & 1);
    c->reg.mmc3.low = (uint8_t)zxr_u8(r);
    c->irq = (uint8_t)(zxr_u8(r) & 1);
    if (r->bad) return 0;
    if (!is_mmc6(c)) {
        c->ram_enabled = (c->reg.mmc3.protect & 0x80) != 0;
        c->ram_writable = !(c->reg.mmc3.protect & 0x40);
    }
    apply(c);
    return 1;
}

const NESMapperOps nes_mapper004 = {
    .mapper = 4, .init = init, .cpu_read = read, .cpu_peek = peek, .cpu_write = write,
    .ppu_addr = ppu_addr, .ppu_read = nes_cart_ppu_read, .ppu_write = nes_cart_ppu_write,
    .cpu_clock = cpu_clock, .save = save, .load = load
};
