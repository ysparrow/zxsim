/*
 * dma.c - the DMA units. They halt the CPU on a read cycle (never on a write)
 * and then use the bus themselves. CPU cycles alternate between "get" (even
 * cycle numbers: DMA reads) and "put" (odd: DMA writes).
 *
 * OAM DMA: a halt cycle, an alignment cycle if needed, then 256 get/put pairs.
 * DMC DMA: a halt cycle, a dummy cycle, an alignment cycle if needed, then one
 * get. The APU asks with dmc_request from cycle dmc_start on: a load (after a
 * $4015 write) is due on a get cycle and normally costs 3 cycles, a reload on a
 * put cycle and costs 4. Halt and dummy overlap a running OAM DMA; the DMC get
 * has priority over it.
 *
 * While stopped the 2A03 repeats the CPU's read, side effects included. The PAL
 * 2A07 does not show that on its registers.
 */
#include "nes_internal.h"

static void stall(NESMachine *m, uint16_t addr)
{
    if (m->region == NES_REGION_PAL && addr >= 0x2000 && addr < 0x4020) nes_bus_idle(m);
    else nes_bus_read(m, addr);
}

void nes_dma_run(NESMachine *m, uint16_t addr)
{
    unsigned count = 0, dmc_cycles = 0;
    uint8_t byte = 0, have = 0, halted = 0;
    do {
        const uint64_t next = m->cycles + 1;
        const int get = !(next & 1);
        const int dmc = m->apu.dmc_request && next >= m->apu.dmc_start;
        if (!dmc) dmc_cycles = 0;
        if (dmc_cycles >= 2 && get) {
            nes_apu_dmc_provide(&m->apu, nes_bus_dma_read(m, m->apu.dmc_address, addr, 1));
            dmc_cycles = 0;
        } else {
            if (m->dma.oam_pending && halted && get && !have) {
                byte = nes_bus_dma_read(m, (uint16_t)((m->dma.page << 8) | count), addr, 0);
                have = 1;
            } else if (m->dma.oam_pending && halted && !get && have) {
                nes_bus_write(m, 0x2004, byte);
                have = 0;
                if (++count == 256) m->dma.oam_pending = 0;
            } else {
                stall(m, addr);                         /* halt, dummy or alignment */
            }
            if (dmc && dmc_cycles < 2) dmc_cycles++;
        }
        halted = 1;
    } while (m->dma.oam_pending || (m->apu.dmc_request && m->cycles + 1 >= m->apu.dmc_start));
}
