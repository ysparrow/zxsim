/* mapper000.c - NROM. */
#include "nes_internal.h"

static void init(NESCart *c) { (void)c; }      /* the default maps are NROM */

const NESMapperOps nes_mapper000 = {
    0, init, NULL, nes_cart_cpu_read, nes_cart_cpu_peek, nes_cart_cpu_write, NULL, NULL,
    nes_cart_ppu_read, nes_cart_ppu_write, NULL, NULL, NULL
};
