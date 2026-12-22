/* nesdebug.h - debugging aids for tools and tests. Not part of the front-end
 * contract (nesmachine.h); the functions have no side effects. */
#ifndef NESDEBUG_H
#define NESDEBUG_H

#include "nesmachine.h"

#ifdef __cplusplus
extern "C" {
#endif

/* PPU address space: $0000-$3EFF through the cartridge, $3F00-$3FFF palette. */
uint8_t nes_debug_ppu_peek(const NESMachine *m, uint16_t addr);
/* Base address ($2000..$2C00) of the nametable the scroll registers select. */
uint16_t nes_debug_nametable(const NESMachine *m);
/* One of the 256 bytes of sprite memory. */
uint8_t nes_debug_oam(const NESMachine *m, uint8_t index);

#ifdef __cplusplus
}
#endif
#endif
