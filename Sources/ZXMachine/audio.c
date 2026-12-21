/* audio.c - band-limited synthesis of the 1-bit beeper (+MIC, +tape EAR).
 *
 * The output level is a piecewise-constant function of time with edges at
 * exact T-states. Each edge adds a windowed-sinc impulse (sub-sample accurate,
 * 256 phases, 24 taps) to a delta accumulator; the output is the running sum
 * of that accumulator (= band-limited steps), followed by a DC blocker.
 */
#include "machine_internal.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define LAG (ZX_AUDIO_TAPS / 2)

void zx_audio_init(ZXMachine *m)
{
    m->acc = (double *)calloc(ZX_AUDIO_RING, sizeof(double));
    m->out = (float *)calloc(ZX_AUDIO_OUT_CAP, sizeof(float));
    const double fc = 0.94;                       /* of Nyquist, in cycles/sample * 2 */
    for (int p = 0; p < ZX_AUDIO_PHASES; p++) {
        double f = (double)p / ZX_AUDIO_PHASES, sum = 0, h[ZX_AUDIO_TAPS];
        for (int k = 0; k < ZX_AUDIO_TAPS; k++) {
            double tau = (double)(k - (LAG - 1)) - f;       /* output sample i = n-LAG+1+k */
            double w = 0.42 + 0.5 * cos(M_PI * tau / LAG) + 0.08 * cos(2 * M_PI * tau / LAG);
            double x = M_PI * tau * fc;
            double s = fabs(x) < 1e-9 ? 1.0 : sin(x) / x;
            h[k] = (fabs(tau) < LAG) ? s * w * fc : 0;
            sum += h[k];
        }
        for (int k = 0; k < ZX_AUDIO_TAPS; k++) m->kernel[p][k] = (float)(h[k] / sum);
    }
    m->audio_rate = 48000;
}

void zx_audio_free(ZXMachine *m)
{
    free(m->acc); m->acc = NULL;
    free(m->out); m->out = NULL;
}

static inline double sample_pos(const ZXMachine *m, uint64_t abs_t)
{
    return (double)abs_t * (double)m->audio_rate / (double)ZX_CPU_CLOCK;
}

void zx_audio_reset(ZXMachine *m, uint64_t abs_t)
{
    memset(m->acc, 0, ZX_AUDIO_RING * sizeof(double));
    m->next_sample = (int64_t)floor(sample_pos(m, abs_t));
    m->integ = m->cur_level;
    m->hp_prev_in = m->integ;
    m->hp_prev_out = 0;
    m->out_head = m->out_count = 0;
}

void zx_audio_set_rate(ZXMachine *m, int rate, uint64_t abs_t)
{
    if (rate < 8000) rate = 8000;
    if (rate > 192000) rate = 192000;
    m->audio_rate = rate;
    zx_audio_reset(m, abs_t);
}

void zx_audio_level(ZXMachine *m, uint64_t abs_t, float level)
{
    float delta = level - m->cur_level;
    if (delta == 0) return;
    m->cur_level = level;
    double x = sample_pos(m, abs_t);
    int64_t n = (int64_t)floor(x);
    int ph = (int)((x - (double)n) * ZX_AUDIO_PHASES);
    if (ph >= ZX_AUDIO_PHASES) ph = ZX_AUDIO_PHASES - 1;
    int64_t first = n - (LAG - 1);
    if (first + ZX_AUDIO_TAPS <= m->next_sample) {      /* too late: all samples already emitted */
        m->integ += delta;
        return;
    }
    const float *k = m->kernel[ph];
    for (int i = 0; i < ZX_AUDIO_TAPS; i++) {
        int64_t s = first + i;
        if (s < m->next_sample) { m->integ += (double)delta * k[i]; continue; }
        m->acc[s & (ZX_AUDIO_RING - 1)] += (double)delta * k[i];
    }
}

static void push_out(ZXMachine *m, float v)
{
    size_t idx;
    if (m->out_count == ZX_AUDIO_OUT_CAP) {            /* drop the oldest */
        m->out_head = (m->out_head + 1) & (ZX_AUDIO_OUT_CAP - 1);
        m->out_count--;
    }
    idx = (m->out_head + m->out_count) & (ZX_AUDIO_OUT_CAP - 1);
    m->out[idx] = v;
    m->out_count++;
}

void zx_audio_end_frame(ZXMachine *m, uint64_t abs_t_end)
{
    int64_t last = (int64_t)floor(sample_pos(m, abs_t_end)) - LAG;   /* exclusive */
    const double hp = 0.9985;                                          /* ~11 Hz at 48 kHz */
    while (m->next_sample < last) {
        size_t i = (size_t)(m->next_sample & (ZX_AUDIO_RING - 1));
        m->integ += m->acc[i];
        m->acc[i] = 0;
        double y = m->integ;
        double o = y - m->hp_prev_in + hp * m->hp_prev_out;
        m->hp_prev_in = y;
        m->hp_prev_out = o;
        push_out(m, (float)o);
        m->next_sample++;
    }
}

size_t zx_machine_audio_read(ZXMachine *m, float *out, size_t max)
{
    size_t n = m->out_count < max ? m->out_count : max;
    for (size_t i = 0; i < n; i++) out[i] = m->out[(m->out_head + i) & (ZX_AUDIO_OUT_CAP - 1)];
    m->out_head = (m->out_head + n) & (ZX_AUDIO_OUT_CAP - 1);
    m->out_count -= n;
    return n;
}
