/*
 * machine.c - CPU bus, clocks, controllers and the public API.
 *
 * Clocking: a CPU cycle is 12 (NTSC), 16 (PAL) or 15 (Dendy) master clocks and
 * a PPU dot 4, 5 or 5. The access happens in the middle of the cycle, one
 * master clock earlier for reads and one later for writes; the PPU is run up
 * to that point, the access is made, and the PPU is run to the end of the
 * cycle. The PPU trails the master clock by one clock. The CPU core samples
 * NMI and IRQ when the callback returns, i.e. at the end of the cycle.
 */
#include <stdio.h>
#include "nes_internal.h"

static const NESTiming timings[3] = {
    { 12, 4, 262, 241, 39375000, 22 },      /* NTSC: 1789772.7 Hz */
    { 16, 5, 312, 241, 53203425, 32 },      /* PAL:  1662607.0 Hz */
    { 15, 5, 312, 291, 3546895, 2 },        /* Dendy: 1773447.5 Hz */
};

const NESTiming *nes_timing(NESRegion r)
{
    return &timings[r == NES_REGION_PAL ? 1 : r == NES_REGION_DENDY ? 2 : 0];
}

double nes_region_frame_seconds(NESRegion r)
{
    const NESTiming *t = nes_timing(r);
    double dots = 341.0 * t->lines;
    if (t->ppu_clocks == 4) dots -= 0.5;        /* every other frame is a dot short */
    return dots * t->ppu_clocks / t->cpu_clocks * t->cpu_hz_den / t->cpu_hz_num;
}

/* ------------------------------------------------------------------ clocks */
static inline void run_ppu(NESMachine *m)
{
    const unsigned dot = m->timing->ppu_clocks;
    while (m->ppu_master + dot + 1 <= m->master) {
        m->ppu_master += dot;
        nes_ppu_tick(m);
    }
}

static inline void begin_cycle(NESMachine *m, int is_write)
{
    m->cycles++;
    nes_apu_clock(&m->apu);
    if (m->has_cart && m->cart.ops->cpu_clock) m->cart.ops->cpu_clock(&m->cart);
    m->master += (unsigned)(m->timing->cpu_clocks / 2 + (is_write ? 1 : -1));
    run_ppu(m);
}

static inline void end_cycle(NESMachine *m, int is_write)
{
    const unsigned len = m->timing->cpu_clocks;
    m->master += len - (unsigned)(len / 2 + (is_write ? 1 : -1));
    run_ppu(m);
    m->cpu.nmi_line = (uint8_t)nes_ppu_nmi(&m->ppu);
    m->cpu.irq_line = (uint8_t)(nes_apu_irq(&m->apu) || (m->has_cart && m->cart.irq));
}

/* --------------------------------------------------------------------- bus */
static uint8_t read_pad(NESMachine *m, int port)
{
    uint8_t bit;
    /* The controller sees one clock for reads on consecutive cycles (DMA repeats them). */
    const int again = m->dma.pad_read[port] && m->dma.pad_read[port] + 1 == m->cycles;
    m->dma.pad_read[port] = m->cycles;
    if (again) {
        bit = m->dma.pad_bit[port];
    } else if (m->strobe) {
        bit = m->pad[port] & 1;
    } else {
        bit = m->pad_shift[port] & 1;
        m->pad_shift[port] = (uint8_t)((m->pad_shift[port] >> 1) | 0x80);
    }
    m->dma.pad_bit[port] = bit;
    return (uint8_t)((m->open_bus & 0xE0) | bit);
}

uint8_t nes_bus_read(NESMachine *m, uint16_t addr)
{
    uint8_t v;
    begin_cycle(m, 0);
    if (addr < 0x2000) v = m->ram[addr & 0x7FF];
    else if (addr < 0x4000) v = nes_ppu_read(m, addr);
    else if (addr == 0x4015) {
        /* Read inside the chip: the external bus keeps its value, and bit 5
         * comes from the internal one, which DMC DMA does not drive. */
        v = nes_apu_read_status(&m->apu, m->dma.cpu_bus);
        m->dma.cpu_bus = v;
        end_cycle(m, 0);
        return v;
    }
    else if (addr == 0x4016 || addr == 0x4017) v = read_pad(m, addr & 1);
    else if (addr < 0x4020 || !m->has_cart) v = m->open_bus;
    else v = m->cart.ops->cpu_read(&m->cart, addr, m->open_bus);
    m->open_bus = m->dma.cpu_bus = v;
    end_cycle(m, 0);
    return v;
}

void nes_bus_write(NESMachine *m, uint16_t addr, uint8_t value)
{
    begin_cycle(m, 1);
    m->open_bus = m->dma.cpu_bus = value;
    if (addr < 0x2000) m->ram[addr & 0x7FF] = value;
    else if (addr < 0x4000) nes_ppu_write(m, addr, value);
    else if (addr == 0x4014) { m->dma.oam_pending = 1; m->dma.page = value; }
    else if (addr == 0x4016) {
        /* The strobe pin only changes going into a put (odd) cycle: a pulse
         * that covers none never reaches the controllers. */
        if (!m->strobe && (value & 1)) m->dma.strobe_cycle = m->cycles;
        if (m->strobe && !(value & 1) && ((m->cycles & 1) || m->cycles - m->dma.strobe_cycle >= 2)) {
            m->pad_shift[0] = m->pad[0];
            m->pad_shift[1] = m->pad[1];
        }
        m->strobe = value & 1;
    }
    else if (addr < 0x4018) nes_apu_write(&m->apu, addr, value);
    if (m->has_cart) {
        if (addr >= 0x4020) m->cart.ops->cpu_write(&m->cart, addr, value, m->cycles);
        else if (m->cart.ops->cpu_snoop) m->cart.ops->cpu_snoop(&m->cart, addr, value);
    }
    end_cycle(m, 1);
}

uint8_t nes_bus_dma_read(NESMachine *m, uint16_t addr, uint16_t halted, int dmc)
{
    const int io = (addr & 0xFFE0) == 0x4000;
    const int floating = addr >= 0x4000 && addr < 0x6000;    /* nothing drives the bus */
    uint8_t v;
    begin_cycle(m, 0);
    if (io) v = m->open_bus;                    /* the registers decode the CPU's address */
    else if (addr < 0x2000) v = m->ram[addr & 0x7FF];
    else if (addr < 0x4000) v = nes_ppu_read(m, addr);
    else if (addr < 0x4020 || !m->has_cart) v = m->open_bus;
    else v = m->cart.ops->cpu_read(&m->cart, addr, m->open_bus);
    m->open_bus = v;
    /* While the CPU is stopped on $4000-$401F the registers are enabled for any
     * address, by its low five bits (2A03 bus conflicts). $4015 is read inside
     * the chip: OAM DMA gets it, a sample keeps the external byte. A controller
     * is clocked; its bits show in a sample and on an open bus. */
    if ((halted & 0xFFE0) == 0x4000) {
        const unsigned reg = addr & 0x1F;
        if (reg == 0x15) {
            const uint8_t s = nes_apu_read_status(&m->apu, m->open_bus);
            if (!dmc) v = s;
            if (floating) m->open_bus = v;
        } else if (reg == 0x16 || reg == 0x17) {
            const uint8_t pad = read_pad(m, reg & 1);
            if (floating || dmc) m->open_bus = v = (uint8_t)((v & 0xE0) | (pad & 0x1F));
        }
    }
    end_cycle(m, 0);
    return v;
}

void nes_bus_idle(NESMachine *m)
{
    begin_cycle(m, 0);
    end_cycle(m, 0);
}

static uint8_t cpu_read_cb(void *ctx, uint16_t addr)
{
    NESMachine *m = (NESMachine *)ctx;
    if (m->dma.oam_pending || (m->apu.dmc_request && m->cycles + 1 >= m->apu.dmc_start))
        nes_dma_run(m, addr);
    return nes_bus_read(m, addr);
}
static void cpu_write_cb(void *ctx, uint16_t addr, uint8_t v) { nes_bus_write((NESMachine *)ctx, addr, v); }

/* -------------------------------------------------------------- life cycle */
NESMachine *nes_machine_create(void)
{
    NESMachine *m = (NESMachine *)calloc(1, sizeof *m);
    if (!m) return NULL;
    m->cpu.bus.ctx = m;
    m->cpu.bus.read = cpu_read_cb;
    m->cpu.bus.write = cpu_write_cb;
    m->region = NES_REGION_NTSC;
    m->region_choice = NES_REGION_AUTO;
    m->timing = nes_timing(m->region);
    m->apu.rate = 48000;
    nes_machine_power(m);
    return m;
}

void nes_machine_free(NESMachine *m)
{
    if (!m) return;
    nes_cart_free(&m->cart);
    free(m);
}

void nes_machine_power(NESMachine *m)
{
    m->timing = nes_timing(m->region);
    m->cycles = m->master = m->ppu_master = 0;
    m->frames = 0;
    memset(m->ram, 0, sizeof m->ram);
    m->open_bus = 0;
    m->strobe = 0;
    m->pad_shift[0] = m->pad_shift[1] = 0;
    memset(&m->dma, 0, sizeof m->dma);
    for (int i = 0; i < NES_SCREEN_W * NES_SCREEN_H; i++) m->fb[i] = 0x0F;
    nes_apu_init(&m->apu, m->region, m->apu.rate);
    nes_ppu_power(m);
    m6502_init(&m->cpu);
    if (m->has_cart) {
        nes_cart_power(&m->cart);
        m6502_reset(&m->cpu);
    }
}

void nes_machine_reset(NESMachine *m)
{
    if (!m->has_cart) return;
    memset(&m->dma, 0, sizeof m->dma);
    nes_apu_reset(&m->apu);
    nes_ppu_reset(m);
    if (m->cart.ops->reset) m->cart.ops->reset(&m->cart);
    m->cpu.nmi_line = m->cpu.irq_line = m->cpu.nmi_prev = 0;
    m6502_reset(&m->cpu);
}

int nes_machine_load_rom(NESMachine *m, const uint8_t *data, size_t len, const char *filename,
                         NESRegion region, char *err, size_t errlen)
{
    NESCart *c = (NESCart *)calloc(1, sizeof *c);
    if (!c) { if (err && errlen) snprintf(err, errlen, "out of memory"); return 0; }
    if (!nes_cart_load(c, data, len, filename, 0, err, errlen)) { free(c); return 0; }
    nes_cart_free(&m->cart);
    m->cart = *c;
    free(c);
    m->has_cart = 1;
    m->region_choice = region;
    m->region = region == NES_REGION_AUTO ? m->cart.info.region : region;
    nes_machine_power(m);
    return 1;
}

int nes_machine_cart_info(const NESMachine *m, NESCartInfo *info)
{
    if (!m->has_cart) return 0;
    *info = m->cart.info;
    return 1;
}

int nes_rom_info(const uint8_t *data, size_t len, const char *filename, NESCartInfo *info,
                 char *err, size_t errlen)
{
    NESCart *c = (NESCart *)calloc(1, sizeof *c);
    if (!c) { if (err && errlen) snprintf(err, errlen, "out of memory"); return 0; }
    int ok = nes_cart_load(c, data, len, filename, 1, err, errlen);
    if (ok) { *info = c->info; nes_cart_free(c); }
    free(c);
    return ok;
}

void nes_machine_set_region(NESMachine *m, NESRegion r)
{
    NESRegion use = r != NES_REGION_AUTO ? r : m->has_cart ? m->cart.info.region : NES_REGION_NTSC;
    m->region_choice = r;
    if (use == m->region) return;
    m->region = use;
    nes_machine_power(m);
}

NESRegion nes_machine_region(const NESMachine *m) { return m->region; }

/* ----------------------------------------------------------------- running */
void nes_machine_run_frame(NESMachine *m)
{
    if (!m->has_cart) {
        for (int i = 0; i < NES_SCREEN_W * NES_SCREEN_H; i++) m->fb[i] = 0x0F;
        uint64_t n = (uint64_t)(nes_region_frame_seconds(m->region) * m->timing->cpu_hz_num /
                                m->timing->cpu_hz_den);
        while (n--) nes_apu_clock(&m->apu);
        m->frames++;
        return;
    }
    m->ppu.frame_done = 0;
    while (!m->ppu.frame_done) m6502_step(&m->cpu);
}

void nes_machine_step(NESMachine *m)
{
    if (m->has_cart) m6502_step(&m->cpu);
}

uint64_t nes_machine_frame_count(const NESMachine *m) { return m->frames; }
const uint16_t *nes_machine_framebuffer(const NESMachine *m) { return m->fb; }

void nes_machine_frame_info(const NESMachine *m, NESFrameInfo *info)
{
    const int ntsc = m->region == NES_REGION_NTSC;
    info->region = m->region;
    info->phase = m->ppu.done_phase;
    info->samples_per_dot = ntsc ? 8 : 10;
    info->phase_per_line = (341 * info->samples_per_dot) % 12;
    info->first_line_odd = 0;       /* 312 lines: the V-switch parity never changes */
    info->pixel_aspect = ntsc ? 8.0 / 7.0 : 1.3862;
}

/* --------------------------------------------------------- input and audio */
void nes_machine_set_pad(NESMachine *m, int port, uint8_t buttons)
{
    if (port == 0 || port == 1) m->pad[port] = buttons;
}

void nes_machine_set_audio_rate(NESMachine *m, int sample_rate)
{
    if (sample_rate < 1000) sample_rate = 1000;
    if (sample_rate > 384000) sample_rate = 384000;
    nes_apu_set_rate(&m->apu, sample_rate);
}

size_t nes_machine_audio_read(NESMachine *m, float *out, size_t max) { return nes_apu_read(&m->apu, out, max); }

/* ------------------------------------------------------------- battery RAM */
size_t nes_machine_battery_size(const NESMachine *m) { return m->has_cart ? m->cart.battery_size : 0; }

size_t nes_machine_battery_read(const NESMachine *m, uint8_t *out, size_t cap)
{
    size_t n = nes_machine_battery_size(m);
    if (n > cap) n = cap;
    if (n) memcpy(out, m->cart.prg_ram + m->cart.battery_offset, n);
    return n;
}

int nes_machine_battery_write(NESMachine *m, const uint8_t *data, size_t len)
{
    if (!len || len != nes_machine_battery_size(m)) return 0;
    memcpy(m->cart.prg_ram + m->cart.battery_offset, data, len);
    m->cart.battery_dirty = 0;
    return 1;
}

int nes_machine_battery_dirty(NESMachine *m, int clear)
{
    int d = m->has_cart && m->cart.battery_dirty;
    if (clear) m->cart.battery_dirty = 0;
    return d;
}

/* ------------------------------------------------------------------- debug */
uint8_t nes_machine_peek(const NESMachine *m, uint16_t addr)
{
    if (addr < 0x2000) return m->ram[addr & 0x7FF];
    if (addr < 0x4000) return m->ppu.latch;
    if (addr == 0x4015) return nes_apu_peek_status(&m->apu);
    if (addr < 0x4020 || !m->has_cart) return m->open_bus;
    return m->cart.ops->cpu_peek(&m->cart, addr);
}

void nes_machine_poke(NESMachine *m, uint16_t addr, uint8_t value)
{
    if (addr < 0x2000) m->ram[addr & 0x7FF] = value;
    else if (addr >= 0x6000 && addr < 0x8000 && m->has_cart) nes_cart_ram_write(&m->cart, addr, value);
}

struct M6502 *nes_machine_cpu(NESMachine *m) { return &m->cpu; }
uint64_t nes_machine_cycles(const NESMachine *m) { return m->cycles; }

void nes_machine_beam(const NESMachine *m, int *scanline, int *dot)
{
    if (scanline) *scanline = m->ppu.scanline;
    if (dot) *dot = m->ppu.dot;
}
