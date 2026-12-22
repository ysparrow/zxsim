/*
 * apu.c - the 2A03 / 2A07 audio unit: two pulses, triangle, noise, DMC, frame
 * counter, mixer and resampler. Dendy uses the NTSC tables.
 *
 * nes_apu_clock() runs once at the start of every CPU cycle; a register access
 * of that cycle comes after it. Even cycles are "get" cycles (dma.c). Most
 * cycles only advance the resampler: the units run at the next `event`, and the
 * timers of channels that cannot be heard are caught up then (sync_timers).
 *
 * Output: the DAC level is a piecewise-constant function of time with steps at
 * exact CPU cycles. Each step adds a windowed-sinc impulse to a ring of deltas
 * whose running sum is the signal, followed by the console's filters (high-pass
 * 90 Hz and 440 Hz, low-pass 14 kHz), and then a fixed gain of 2 with a hard
 * limit at +-1. The synthesis is integer arithmetic; floating point only builds
 * the tables and scales the finished sample.
 */
#include <math.h>
#include "nes_internal.h"

/* No fused multiply-add: results must not depend on the compiler. */
#if defined(_MSC_VER)
#pragma fp_contract(off)
#elif defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static const uint8_t length_table[32] = {
    10, 254, 20, 2, 40, 4, 80, 6, 160, 8, 60, 10, 14, 12, 26, 14,
    12, 16, 24, 18, 48, 20, 96, 22, 192, 24, 72, 26, 16, 28, 32, 30,
};
static const uint8_t duty_table[4] = { 0x02, 0x06, 0x1E, 0xF9 };      /* bit = sequencer step */
static const uint16_t noise_periods[2][16] = {
    { 4, 8, 16, 32, 64, 96, 128, 160, 202, 254, 380, 508, 762, 1016, 2034, 4068 },
    { 4, 8, 14, 30, 60, 88, 118, 148, 188, 236, 354, 472, 708, 944, 1890, 3778 },
};
static const uint16_t dmc_periods[2][16] = {
    { 428, 380, 340, 320, 286, 254, 226, 214, 190, 160, 142, 128, 106, 84, 72, 54 },
    { 398, 354, 316, 298, 276, 236, 210, 198, 176, 148, 132, 118, 98, 78, 66, 50 },
};
/* Frame counter, in CPU cycles after its reset: the three quarter/half steps,
 * the first of the three 4-step IRQ cycles, and the last 5-step clock. */
static const uint32_t frame_steps[2][5] = {
    { 7457, 14913, 22371, 29828, 37281 },
    { 8313, 16627, 24939, 33252, 41565 },
};

static inline int is_pal(const NESApu *a) { return a->region == NES_REGION_PAL; }

static uint64_t frame_following(const NESApu *a, uint64_t now);
static void sync_timers(NESApu *a, uint64_t upto);

/* ------------------------------------------------------------------ output */
static int sweep_target(const NESPulse *p, int first)
{
    const int change = p->period >> (p->sweep & 7);
    if (!(p->sweep & 8)) return p->period + change;
    const int t = p->period - change - (first ? 1 : 0);       /* ones' / two's complement */
    return t < 0 ? 0 : t;
}

static inline int sweep_mutes(const NESPulse *p, int first)
{
    return p->period < 8 || sweep_target(p, first) > 0x7FF;
}

static inline unsigned envelope_volume(const NESEnvelope *e)
{
    return (e->reg & 0x10) ? (e->reg & 0x0Fu) : e->decay;
}

static inline unsigned pulse_output(const NESApu *a, int i)
{
    const NESPulse *p = &a->pulse[i];
    if (!p->length || !((duty_table[p->env.reg >> 6] >> p->step) & 1) || sweep_mutes(p, i == 0)) return 0;
    return envelope_volume(&p->env);
}

/* Twice the triangle's DAC value. Periods below 2 are ultrasonic: the average. */
static inline unsigned triangle_output(const NESTriangle *t)
{
    if (t->period < 2) return 15;
    return 2u * (t->step < 16 ? 15u - t->step : t->step - 16u);
}

static inline uint32_t channel_key(const NESApu *a)
{
    const unsigned noise = a->noise.length && !(a->noise.lfsr & 1) ? envelope_volume(&a->noise.env) : 0;
    return (pulse_output(a, 0) + pulse_output(a, 1)) | (triangle_output(&a->tri) << 5) |
           (noise << 10) | ((uint32_t)a->dmc.level << 14);
}

/* The documented non-linear mixer, 0 .. about 1, in Q24. */
static int32_t mix_level(uint32_t key)
{
    const unsigned pulses = key & 31, tri2 = (key >> 5) & 31, noise = (key >> 10) & 15, dmc = key >> 14;
    double out = 0;
    if (pulses) {
        const double d = 8128.0 / (double)pulses;
        out = 95.88 / (d + 100.0);
    }
    if (tri2 || noise || dmc) {
        const double t = (double)tri2 / 16454.0;
        const double n = (double)noise / 12241.0;
        const double s = (double)dmc / 22638.0;
        const double sum = t + n + s;
        const double d = 1.0 / sum;
        out += 159.79 / (d + 100.0);
    }
    return (int32_t)(out * 16777216.0 + 0.5);
}

static void update_output(NESApu *a)
{
    const uint32_t key = channel_key(a);
    if (key == a->mix_key) return;
    a->mix_key = key;
    const int32_t level = mix_level(key);
    const int64_t delta = (int64_t)level - a->level;
    if (!delta) return;
    a->level = level;
    const int32_t *k = a->kernel[a->sample_acc * NES_APU_PHASES / a->cpu_hz_num];
    for (unsigned i = 0; i < NES_APU_TAPS; i++) a->ring[(a->ring_pos + i) & (NES_APU_RING - 1)] += delta * k[i];
}

static void emit_sample(NESApu *a)
{
    const int64_t one = (int64_t)1 << 30;
    a->integ += a->ring[a->ring_pos];
    a->ring[a->ring_pos] = 0;
    a->ring_pos = (a->ring_pos + 1) & (NES_APU_RING - 1);

    const int64_t x = a->integ / 32768;                                 /* Q24 */
    const int64_t y1 = a->hp1_a * (a->hp1_out + x - a->hp1_in) / one;
    a->hp2_out = a->hp2_a * (a->hp2_out + y1 - a->hp1_out) / one;
    a->hp1_in = x;
    a->hp1_out = y1;
    a->lp_out += a->lp_b * (a->hp2_out - a->lp_out) / one;

    /* Twice the DAC level: at unity, games would be very quiet (typically a
     * peak of 0.2). The rare peaks beyond full scale are clipped. */
    float v = (float)a->lp_out / 8388608.0f;
    if (v > 1.0f) v = 1.0f;
    if (v < -1.0f) v = -1.0f;
    if (a->pending == NES_APU_MAX_PENDING) {                            /* drop the oldest */
        a->out_head = (a->out_head + 1) % NES_APU_MAX_PENDING;
        a->pending--;
    }
    a->out[(a->out_head + a->pending) % NES_APU_MAX_PENDING] = v;
    a->pending++;
}

static void build_filters(NESApu *a)
{
    const double rate = a->rate, fc = 0.94;                     /* of Nyquist */
    const int lag = NES_APU_TAPS / 2;
    for (int p = 0; p < NES_APU_PHASES; p++) {
        const double f = (double)p / NES_APU_PHASES;
        double h[NES_APU_TAPS], sum = 0;
        for (int k = 0; k < NES_APU_TAPS; k++) {
            const double tau = (double)(k - (lag - 1)) - f;
            const double w = 0.42 + 0.5 * cos(M_PI * tau / lag) + 0.08 * cos(2 * M_PI * tau / lag);
            const double x = M_PI * tau * fc;
            const double s = fabs(x) < 1e-9 ? 1.0 : sin(x) / x;
            h[k] = fabs(tau) < lag ? s * w * fc : 0;
            sum += h[k];
        }
        int32_t total = 0;
        for (int k = 0; k < NES_APU_TAPS; k++) {
            a->kernel[p][k] = (int32_t)floor(h[k] / sum * 32768.0 + 0.5);
            total += a->kernel[p][k];
        }
        a->kernel[p][f < 0.5 ? lag - 1 : lag] += 32768 - total;  /* exact DC gain */
    }
    const double q = 1073741824.0;
    a->hp1_a = (int32_t)(exp(-2 * M_PI * 90.0 / rate) * q + 0.5);
    a->hp2_a = (int32_t)(exp(-2 * M_PI * 440.0 / rate) * q + 0.5);
    a->lp_b = (int32_t)((1.0 - exp(-2 * M_PI * 14000.0 / rate)) * q + 0.5);
}

/* Restarts the output at the present level, without a click. */
static void reset_output(NESApu *a)
{
    a->mix_key = channel_key(a);
    a->level = mix_level(a->mix_key);
    memset(a->ring, 0, sizeof a->ring);
    a->ring_pos = 0;
    a->integ = (int64_t)a->level * 32768;
    a->hp1_in = a->level;
    a->hp1_out = a->hp2_out = a->lp_out = 0;
    a->sample_acc = 0;
    a->pending = a->out_head = 0;
}

/* ------------------------------------------------------------- power/reset */
void nes_apu_init(NESApu *a, NESRegion r, int rate)
{
    memset(a, 0, sizeof *a);
    a->rate = rate;
    nes_apu_set_region(a, r);
    for (int i = 0; i < 2; i++) a->pulse[i].next = 2;
    a->tri.next = 1;
    a->noise.lfsr = 1;
    a->noise.next = noise_periods[is_pal(a)][0];
    a->dmc.next = dmc_periods[is_pal(a)][0];     /* even: expires on get cycles */
    a->dmc.bits = 8;
    a->dmc.silence = 1;
    a->dmc.sample_addr = 0xC000;
    a->dmc.sample_length = 1;
    a->frame_next = frame_following(a, 0);
    a->event = 1;
    build_filters(a);
    reset_output(a);
}

void nes_apu_reset(NESApu *a)
{
    sync_timers(a, a->cycle);
    nes_apu_write(a, 0x4015, 0);
    a->dmc.remaining = 0;
    a->dmc.disable_delay = 0;
    a->frame_irq = a->dmc_irq = a->frame_irq_clear = 0;
    a->dmc_request = 0;
    a->tri.step = 0;
    a->dmc.level &= 1;
    /* $4017 is written again with its last value, as if just before the reset
     * sequence; it takes effect on a get cycle. */
    a->frame_delay = (a->cycle & 1) ? 1 : 2;
    update_output(a);
    a->event = a->cycle + 1;
}

void nes_apu_set_region(NESApu *a, NESRegion r)
{
    a->region = r;
    a->cpu_hz_num = nes_timing(r)->cpu_hz_num;
    a->cpu_hz_den = nes_timing(r)->cpu_hz_den;
    a->sample_acc = 0;
}

void nes_apu_set_rate(NESApu *a, int rate)
{
    if (rate < 8000) rate = 8000;
    if (rate > 192000) rate = 192000;
    a->rate = rate;
    build_filters(a);
    reset_output(a);
}

/* ------------------------------------------------------------------- units */
static void envelope_clock(NESEnvelope *e)
{
    if (e->start) {
        e->start = 0;
        e->decay = 15;
        e->divider = e->reg & 0x0F;
    } else if (e->divider) {
        e->divider--;
    } else {
        e->divider = e->reg & 0x0F;
        if (e->decay) e->decay--;
        else if (e->reg & 0x20) e->decay = 15;
    }
}

static void quarter_frame(NESApu *a)
{
    envelope_clock(&a->pulse[0].env);
    envelope_clock(&a->pulse[1].env);
    envelope_clock(&a->noise.env);
    NESTriangle *t = &a->tri;
    if (t->reload) t->linear = t->linear_reg & 0x7F;
    else if (t->linear) t->linear--;
    if (!(t->linear_reg & 0x80)) t->reload = 0;
}

static void length_clock(NESApu *a, uint8_t *length, int channel)
{
    if (!*length) return;
    a->length_clocked |= (uint8_t)(1 << channel);
    if (!(a->halt & (1 << channel))) (*length)--;
}

static void half_frame(NESApu *a)
{
    for (int i = 0; i < 2; i++) {
        NESPulse *p = &a->pulse[i];
        length_clock(a, &p->length, i);
        if (!p->sweep_divider && (p->sweep & 0x80) && (p->sweep & 7) && !sweep_mutes(p, i == 0))
            p->period = (uint16_t)sweep_target(p, i == 0);
        if (!p->sweep_divider || p->sweep_reload) {
            p->sweep_divider = (p->sweep >> 4) & 7;
            p->sweep_reload = 0;
        } else {
            p->sweep_divider--;
        }
    }
    length_clock(a, &a->tri.length, 2);
    length_clock(a, &a->noise.length, 3);
}

/* The cycle of the sequencer's next step after `now`. */
static uint64_t frame_following(const NESApu *a, uint64_t now)
{
    const uint32_t *s = frame_steps[is_pal(a)];
    const uint64_t n = now - a->frame_base;
    if (n < s[0]) return a->frame_base + s[0];
    if (n < s[1]) return a->frame_base + s[1];
    if (n < s[2]) return a->frame_base + s[2];
    if (!a->frame_active) return a->frame_base + (n < s[3] ? s[3] : n + 1);
    return a->frame_base + (n < s[4] ? s[4] : n + 1);
}

static void frame_clock(NESApu *a)
{
    const uint32_t *s = frame_steps[is_pal(a)];
    int quarter = 0, half = 0;
    if (a->cycle == a->frame_next) {
        const uint32_t n = (uint32_t)(a->cycle - a->frame_base);
        if (n == s[0] || n == s[2]) {
            quarter = 1;
        } else if (n == s[1]) {
            quarter = half = 1;
        } else if (!a->frame_active) {
            /* The flag is set on three cycles even when inhibited, and then
             * cleared on the last one. */
            a->frame_irq = 1;
            if (n == s[3] + 1) {
                quarter = half = 1;
            } else if (n >= s[3] + 2) {
                if (a->frame_mode & 0x40) a->frame_irq = 0;
                a->frame_base = a->cycle;
            }
        } else if (n == s[4]) {
            quarter = half = 1;
        } else {
            a->frame_base = a->cycle;
        }
        a->frame_next = frame_following(a, a->cycle);
    }
    if (a->frame_delay && !--a->frame_delay) {          /* a $4017 write arrives */
        a->frame_base = a->cycle;
        a->frame_active = a->frame_mode >> 7;
        a->frame_next = frame_following(a, a->cycle);
        if (a->frame_active) quarter = half = 1;
    }
    if (quarter) quarter_frame(a);
    if (half) half_frame(a);
}

/* ------------------------------------------------------------------ timers */
/* Runs the channel timers that expire at or before `upto`. More than one expiry
 * is only ever pending for a channel that cannot be heard. */
static void sync_timers(NESApu *a, uint64_t upto)
{
    for (int i = 0; i < 2; i++) {
        NESPulse *p = &a->pulse[i];
        if (p->next > upto) continue;
        const unsigned period = (p->period + 1u) * 2;
        const uint64_t n = p->next + period > upto ? 1 : (upto - p->next) / period + 1;
        p->next += n * period;
        p->step = (uint8_t)((p->step + n) & 7);
    }
    NESTriangle *t = &a->tri;
    if (t->next <= upto) {
        const unsigned period = t->period + 1u;
        const uint64_t n = t->next + period > upto ? 1 : (upto - t->next) / period + 1;
        t->next += n * period;
        if (t->linear && t->length) t->step = (uint8_t)((t->step + n) & 31);
    }
    NESNoise *no = &a->noise;
    if (no->next <= upto) {
        const unsigned period = noise_periods[is_pal(a)][no->period];
        uint64_t n = no->next + period > upto ? 1 : (upto - no->next) / period + 1;
        no->next += n * period;
        /* Several shifts at once: as many as use only bits already there. */
        const unsigned tap = no->mode ? 6 : 1, most = 15 - tap;
        unsigned r = no->lfsr;
        while (n) {
            const unsigned k = n < most ? (unsigned)n : most;
            r = (r >> k) | (((r ^ (r >> tap)) & ((1u << k) - 1)) << (15 - k));
            n -= k;
        }
        no->lfsr = (uint16_t)r;
    }
}

/* Finds the next cycle at which something observable can change. */
static void schedule(NESApu *a)
{
    const uint64_t now = a->cycle;
    if (a->frame_delay || a->dmc.disable_delay || a->write_pending || a->frame_irq_clear ||
        (a->dmc.abort && a->dmc_request)) {
        a->event = now + 1;
        return;
    }
    uint64_t e = a->frame_next < a->dmc.next ? a->frame_next : a->dmc.next;
    for (int i = 0; i < 2; i++) {
        const NESPulse *p = &a->pulse[i];
        if (p->length && envelope_volume(&p->env) && !sweep_mutes(p, i == 0) && p->next < e) e = p->next;
    }
    const NESTriangle *t = &a->tri;
    if (t->linear && t->length && t->period >= 2 && t->next < e) e = t->next;
    if (a->noise.length && envelope_volume(&a->noise.env) && a->noise.next < e) e = a->noise.next;
    a->event = e;
}

/* Writes to the halt flags and length counters take effect after a length
 * clock of the same cycle; a reload is lost if that clock counted. */
static void apply_writes(NESApu *a)
{
    uint8_t *length[4] = { &a->pulse[0].length, &a->pulse[1].length, &a->tri.length, &a->noise.length };
    a->halt = (uint8_t)((a->pulse[0].env.reg >> 5 & 1) | (a->pulse[1].env.reg >> 4 & 2) |
                        (a->tri.linear_reg >> 5 & 4) | (a->noise.env.reg >> 2 & 8));
    for (int i = 0; i < 4; i++) {
        if ((a->load_pending & (1 << i)) && !(a->length_clocked & (1 << i))) *length[i] = a->load_value[i];
    }
    a->load_pending = a->write_pending = 0;
}

/* -------------------------------------------------------------------- DMC */
static void dmc_want(NESApu *a, uint64_t start)
{
    if (a->dmc_request || a->dmc.buffer_full || !a->dmc.remaining) return;
    if (a->dmc.disable_delay == 1) return;       /* the disable is all but there */
    a->dmc_request = 1;
    a->dmc_start = start > a->dmc.ready ? start : a->dmc.ready;
    /* Due while a disable is on its way: the DMA only gets to halt. */
    a->dmc.abort = a->dmc.disable_delay != 0;
}

static void dmc_restart(NESApu *a)
{
    a->dmc_address = a->dmc.sample_addr;
    a->dmc.remaining = a->dmc.sample_length;
}

static void dmc_clock(NESApu *a)
{
    NESDmc *d = &a->dmc;
    d->next += dmc_periods[is_pal(a)][d->rate];
    if (!d->silence) {
        if (d->shift & 1) { if (d->level <= 125) d->level += 2; }
        else if (d->level >= 2) d->level -= 2;
    }
    d->shift >>= 1;
    if (--d->bits) return;
    d->bits = 8;
    d->silence = !d->buffer_full;
    if (!d->buffer_full) return;
    if (!d->remaining && !d->loop && a->cycle - d->ended <= 2) {
        /* The sample ended just as the buffer emptied: a reload starts and is
         * cut off after its halt cycle. */
        a->dmc_request = d->abort = 1;
        a->dmc_start = a->cycle + 1;
    }
    d->shift = d->buffer;
    d->buffer_full = 0;
    dmc_want(a, a->cycle + 1);                  /* a reload halts on a put cycle */
}

void nes_apu_dmc_provide(NESApu *a, uint8_t value)
{
    NESDmc *d = &a->dmc;
    a->dmc_request = 0;
    a->event = a->cycle + 1;
    if (!d->remaining) return;
    d->buffer = value;
    d->buffer_full = 1;
    a->dmc_address = (uint16_t)((a->dmc_address + 1) | 0x8000);
    if (--d->remaining) return;
    if (d->loop) { dmc_restart(a); return; }
    d->ended = a->cycle;
    if (d->irq_enabled) a->dmc_irq = 1;
}

/* ------------------------------------------------------------------- clock */
static void run_event(NESApu *a)
{
    sync_timers(a, a->cycle - 1);
    if (a->frame_irq_clear && !(a->cycle & 1)) a->frame_irq = a->frame_irq_clear = 0;
    a->length_clocked = 0;
    frame_clock(a);
    if (a->write_pending) apply_writes(a);
    sync_timers(a, a->cycle);
    if (a->cycle == a->dmc.next) dmc_clock(a);
    if (a->dmc.disable_delay && !--a->dmc.disable_delay) {
        a->dmc.remaining = 0;
        if (!a->dmc.abort) a->dmc_request = 0;
    }
    /* An aborted DMA lasts one cycle, or none if the CPU writes in it. */
    if (a->dmc.abort && a->dmc_request && a->cycle >= a->dmc_start) a->dmc_request = a->dmc.abort = 0;
    update_output(a);
    schedule(a);
}

void nes_apu_clock(NESApu *a)
{
    a->cycle++;
    a->sample_acc += (uint64_t)a->rate * a->cpu_hz_den;
    while (a->sample_acc >= a->cpu_hz_num) {
        a->sample_acc -= a->cpu_hz_num;
        emit_sample(a);
    }
    if (a->cycle >= a->event) run_event(a);
}

/* --------------------------------------------------------------- registers */
uint8_t nes_apu_peek_status(const NESApu *a)
{
    return (uint8_t)((a->pulse[0].length ? 0x01 : 0) | (a->pulse[1].length ? 0x02 : 0) |
                     (a->tri.length ? 0x04 : 0) | (a->noise.length ? 0x08 : 0) |
                     (a->dmc.remaining && !a->dmc.disable_delay ? 0x10 : 0) |
                     (a->frame_irq ? 0x40 : 0) | (a->dmc_irq ? 0x80 : 0));
}

uint8_t nes_apu_read_status(NESApu *a, uint8_t open_bus)
{
    const uint8_t v = (uint8_t)(nes_apu_peek_status(a) | (open_bus & 0x20));
    if (a->frame_irq) {
        a->frame_irq_clear = 1;
        a->event = a->cycle + 1;
    }
    return v;
}

static void load_length(NESApu *a, int channel, uint8_t value)
{
    if (!(a->enabled & (1 << channel))) return;
    a->load_value[channel] = length_table[value >> 3];
    a->load_pending |= (uint8_t)(1 << channel);
    a->write_pending = 1;
}

void nes_apu_write(NESApu *a, uint16_t addr, uint8_t value)
{
    sync_timers(a, a->cycle);                   /* before periods or modes change */
    switch (addr) {
    case 0x4000: case 0x4004:
        a->pulse[(addr >> 2) & 1].env.reg = value;
        a->write_pending = 1;
        break;
    case 0x4001: case 0x4005: {
        NESPulse *p = &a->pulse[(addr >> 2) & 1];
        p->sweep = value;
        p->sweep_reload = 1;
        break;
    }
    case 0x4002: case 0x4006: {
        NESPulse *p = &a->pulse[(addr >> 2) & 1];
        p->period = (uint16_t)((p->period & 0x700) | value);
        break;
    }
    case 0x4003: case 0x4007: {
        const int i = (addr >> 2) & 1;
        NESPulse *p = &a->pulse[i];
        p->period = (uint16_t)((p->period & 0xFF) | ((value & 7) << 8));
        load_length(a, i, value);
        p->step = 0;
        p->env.start = 1;
        break;
    }
    case 0x4008:
        a->tri.linear_reg = value;
        a->write_pending = 1;
        break;
    case 0x400A:
        a->tri.period = (uint16_t)((a->tri.period & 0x700) | value);
        break;
    case 0x400B:
        a->tri.period = (uint16_t)((a->tri.period & 0xFF) | ((value & 7) << 8));
        load_length(a, 2, value);
        a->tri.reload = 1;
        break;
    case 0x400C:
        a->noise.env.reg = value;
        a->write_pending = 1;
        break;
    case 0x400E:
        a->noise.mode = value >> 7;
        a->noise.period = value & 15;
        break;
    case 0x400F:
        load_length(a, 3, value);
        a->noise.env.start = 1;
        break;
    case 0x4010:
        a->dmc.irq_enabled = value >> 7;
        a->dmc.loop = (value >> 6) & 1;
        /* A write on the cycle the timer reloads still sets the new period. */
        if (a->dmc.next - a->cycle == dmc_periods[is_pal(a)][a->dmc.rate])
            a->dmc.next = a->cycle + dmc_periods[is_pal(a)][value & 15];
        a->dmc.rate = value & 15;
        if (!a->dmc.irq_enabled) a->dmc_irq = 0;
        break;
    case 0x4011:
        a->dmc.level = value & 0x7F;
        break;
    case 0x4012:
        a->dmc.sample_addr = (uint16_t)(0xC000 | (value << 6));
        break;
    case 0x4013:
        a->dmc.sample_length = (uint16_t)((value << 4) | 1);
        break;
    case 0x4015:
        a->enabled = value & 0x0F;
        a->load_pending &= a->enabled;
        if (!(value & 1)) a->pulse[0].length = 0;
        if (!(value & 2)) a->pulse[1].length = 0;
        if (!(value & 4)) a->tri.length = 0;
        if (!(value & 8)) a->noise.length = 0;
        a->dmc_irq = 0;
        if (!(value & 0x10)) {
            if (a->dmc.remaining && !a->dmc.disable_delay) a->dmc.disable_delay = (a->cycle & 1) ? 3 : 4;
        } else {
            if (a->dmc.disable_delay) { a->dmc.disable_delay = a->dmc.abort = 0; a->dmc.remaining = 0; a->dmc_request = 0; }
            /* A load halts on the first get cycle 3 or more cycles from now;
             * until then a sample started here fetches nothing. */
            const uint64_t get = a->cycle + 3 + ((a->cycle + 3) & 1);
            if (!a->dmc.remaining) { dmc_restart(a); a->dmc.ready = get; }
            dmc_want(a, get);
        }
        break;
    case 0x4017:
        a->frame_mode = value;
        a->frame_delay = (a->cycle & 1) ? 3 : 4;
        if (value & 0x40) a->frame_irq = 0;
        break;
    default:
        return;
    }
    update_output(a);
    a->event = a->cycle + 1;
}

size_t nes_apu_read(NESApu *a, float *out, size_t max)
{
    size_t n = a->pending < max ? a->pending : max;
    for (size_t i = 0; i < n; i++) out[i] = a->out[(a->out_head + i) % NES_APU_MAX_PENDING];
    a->out_head = (uint32_t)((a->out_head + n) % NES_APU_MAX_PENDING);
    a->pending -= (uint32_t)n;
    return n;
}
