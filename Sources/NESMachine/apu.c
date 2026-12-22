/*
 * apu.c - APU. STUB: no channels yet; it only produces silence of the right
 * length. The APU step fills in this file; the interface in nes_internal.h is
 * final.
 */
#include "nes_internal.h"

void nes_apu_init(NESApu *a, NESRegion r, int rate)
{
    memset(a, 0, sizeof *a);
    a->rate = rate;
    nes_apu_set_region(a, r);
}

void nes_apu_reset(NESApu *a)
{
    a->frame_irq = a->dmc_irq = a->dmc_request = 0;
}

void nes_apu_set_region(NESApu *a, NESRegion r)
{
    a->region = r;
    a->cpu_hz_num = nes_timing(r)->cpu_hz_num;
    a->cpu_hz_den = nes_timing(r)->cpu_hz_den;
    a->sample_acc = 0;
}
void nes_apu_set_rate(NESApu *a, int rate) { a->rate = rate; a->sample_acc = 0; a->pending = 0; }

void nes_apu_clock(NESApu *a)
{
    a->sample_acc += (uint64_t)a->rate * a->cpu_hz_den;
    while (a->sample_acc >= a->cpu_hz_num) {
        a->sample_acc -= a->cpu_hz_num;
        if (a->pending < NES_APU_MAX_PENDING) a->pending++;
    }
}

uint8_t nes_apu_peek_status(const NESApu *a) { (void)a; return 0; }
uint8_t nes_apu_read_status(NESApu *a, uint8_t open_bus)
{
    return (uint8_t)(nes_apu_peek_status(a) | (open_bus & 0x20));
}
void nes_apu_write(NESApu *a, uint16_t addr, uint8_t value) { (void)a; (void)addr; (void)value; }
void nes_apu_dmc_provide(NESApu *a, uint8_t value) { (void)value; a->dmc_request = 0; }

size_t nes_apu_read(NESApu *a, float *out, size_t max)
{
    size_t n = a->pending < max ? a->pending : max;
    for (size_t i = 0; i < n; i++) out[i] = 0.0f;
    a->pending -= (uint32_t)n;
    return n;
}
