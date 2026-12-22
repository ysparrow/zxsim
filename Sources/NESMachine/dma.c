/*
 * dma.c - the DMA units. They halt the CPU on a read cycle (never on a write)
 * and then use the bus themselves. CPU cycles alternate between "get" (even
 * cycle numbers: DMA reads) and "put" (odd: DMA writes).
 *
 * DMC DMA (next step): while apu.dmc_request is set, after its halt and dummy
 * cycles it takes the next get cycle, with priority over the OAM read below,
 * and calls nes_apu_dmc_provide().
 */
#include "nes_internal.h"

void nes_dma_run(NESMachine *m, uint16_t addr)
{
    unsigned count = 0;
    uint8_t byte = 0, have = 0;
    nes_bus_read(m, addr);                              /* halt cycle */
    while (m->dma.oam_pending) {
        int get = !((m->cycles + 1) & 1);               /* parity of the coming cycle */
        if (get && !have) {
            byte = nes_bus_read(m, (uint16_t)((m->dma.page << 8) | count));
            have = 1;
        } else if (!get && have) {
            nes_bus_write(m, 0x2004, byte);
            have = 0;
            if (++count == 256) m->dma.oam_pending = 0;
        } else {
            nes_bus_read(m, addr);                      /* alignment */
        }
    }
}
