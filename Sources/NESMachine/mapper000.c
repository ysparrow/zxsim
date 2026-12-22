/* mapper000.c - NROM. */
#include "nes_internal.h"

static void init(NESCart *c) { (void)c; }      /* the default maps are NROM */

const NESMapperOps nes_mapper000 = {
    .mapper = 0, .init = init, .cpu_read = nes_cart_cpu_read, .cpu_peek = nes_cart_cpu_peek,
    .cpu_write = nes_cart_cpu_write, .ppu_read = nes_cart_ppu_read, .ppu_write = nes_cart_ppu_write
};
