/* wav.c - WAV parsing and streaming Schmitt-trigger edge decoder. */
#include "zxtape_internal.h"
#include <math.h>

#define WAV_DEFAULT_HYST   0.1f
#define WAV_DC_TAU         0.030   /* seconds: running-mean time constant        */
#define WAV_PEAK_TAU       0.300   /* seconds: peak-follower decay               */
#define WAV_THR_FLOOR      0.012f  /* absolute threshold floor (fraction of FS)  */

int zx_parse_wav(ZXTape *t, char *err, size_t errlen)
{
    const uint8_t *d = t->data;
    size_t len = t->len;
    if (len < 12 || memcmp(d, "RIFF", 4) || memcmp(d + 8, "WAVE", 4)) {
        zx_set_err(err, errlen, "not a WAV file");
        return 0;
    }
    int have_fmt = 0, have_data = 0;
    unsigned tag = 0, ch = 0, bits = 0;
    uint32_t rate = 0;
    size_t data_off = 0, data_len = 0;
    size_t pos = 12;
    while (pos + 8 <= len) {
        uint32_t csz = rd32(d + pos + 4);
        size_t body = pos + 8;
        size_t avail = len - body;
        size_t sz = csz > avail ? avail : csz;
        if (!memcmp(d + pos, "fmt ", 4) && sz >= 16) {
            tag = rd16(d + body);
            ch = rd16(d + body + 2);
            rate = rd32(d + body + 4);
            bits = rd16(d + body + 14);
            if (tag == 0xFFFE && sz >= 26) tag = rd16(d + body + 24);
            have_fmt = 1;
        } else if (!memcmp(d + pos, "data", 4)) {
            data_off = body;
            data_len = sz;
            have_data = 1;
            if (have_fmt) break;
        }
        if (csz > avail) break;
        pos = body + csz + (csz & 1);
    }
    if (!have_fmt) { zx_set_err(err, errlen, "WAV: missing fmt chunk"); return 0; }
    if (!have_data) { zx_set_err(err, errlen, "WAV: missing data chunk"); return 0; }
    int is_float = 0;
    if (tag == 1) {
        if (bits != 8 && bits != 16 && bits != 24 && bits != 32) {
            zx_set_err(err, errlen, "WAV: unsupported PCM bit depth"); return 0;
        }
    } else if (tag == 3) {
        if (bits != 32 && bits != 64) { zx_set_err(err, errlen, "WAV: unsupported float depth"); return 0; }
        is_float = 1;
    } else {
        zx_set_err(err, errlen, "WAV: unsupported encoding (only PCM and IEEE float)");
        return 0;
    }
    if (ch < 1 || ch > 16) { zx_set_err(err, errlen, "WAV: bad channel count"); return 0; }
    if (rate < 1000 || rate > 4000000) { zx_set_err(err, errlen, "WAV: bad sample rate"); return 0; }

    ZXWav *w = &t->w;
    memset(w, 0, sizeof *w);
    w->data_off = data_off;
    w->rate = rate;
    w->channels = (int)ch;
    w->bits = (int)bits;
    w->is_float = is_float;
    w->bpf = (int)(ch * bits / 8);
    w->frames = data_len / (size_t)w->bpf;
    w->t_per_frame = (double)ZX_TAPE_CLOCK / (double)rate;
    w->hyst = WAV_DEFAULT_HYST;
    w->alpha = (float)(1.0 - exp(-1.0 / (WAV_DC_TAU * rate)));
    w->decay = (float)exp(-1.0 / (WAV_PEAK_TAU * rate));

    ZXBlock *b = zx_add_block(t, ID_WAV, (uint32_t)data_off, (uint32_t)data_len);
    if (!b) { zx_set_err(err, errlen, "out of memory"); return 0; }
    double secs = (double)w->frames / rate;
    snprintf(b->desc, sizeof b->desc, "WAV: %u Hz, %u-bit%s, %s, %.1f s", rate, bits,
             is_float ? " float" : "", ch == 1 ? "mono" : (ch == 2 ? "stereo" : "multichannel"), secs);
    return 1;
}

static float wav_frame(const ZXWav *w, const uint8_t *base, size_t idx)
{
    const uint8_t *p = base + w->data_off + idx * (size_t)w->bpf;
    int bytes = w->bits / 8;
    float sum = 0.0f;
    for (int c = 0; c < w->channels; c++, p += bytes) {
        float v;
        if (w->is_float) {
            if (bytes == 4) { float f; memcpy(&f, p, 4); v = f; }
            else { double f; memcpy(&f, p, 8); v = (float)f; }
            if (!(v == v)) v = 0.0f;
        } else switch (bytes) {
            case 1:  v = ((int)p[0] - 128) * (1.0f / 128.0f); break;
            case 2:  v = (int16_t)(p[0] | (p[1] << 8)) * (1.0f / 32768.0f); break;
            case 3: {
                int32_t s = (int32_t)(((uint32_t)p[0] << 8) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 24));
                v = (float)(s >> 8) * (1.0f / 8388608.0f);
                break; }
            default: {
                int32_t s = (int32_t)rd32(p);
                v = (float)((double)s / 2147483648.0);
                break; }
        }
        sum += v;
    }
    return sum / (float)w->channels;
}

void zx_wav_reset(ZXTape *t)
{
    ZXWav *w = &t->w;
    w->frame = 0;
    w->peak = 0.0f;
    w->yprev = 0.0f;
    w->sch = 0;
    w->last_edge = 0;
    w->tail_done = 0;
    /* initial DC estimate: mean of the first ~20 ms */
    size_t n = w->rate / 50;
    if (n > w->frames) n = w->frames;
    double s = 0.0;
    for (size_t i = 0; i < n; i++) s += wav_frame(w, t->data, i);
    w->mean = n ? (float)(s / (double)n) : 0.0f;
}

int zx_wav_step(ZXTape *t)
{
    ZXWav *w = &t->w;
    const uint8_t *base = t->data;
    while (w->frame < w->frames) {
        size_t i = w->frame++;
        float x = wav_frame(w, base, i);
        w->mean += (x - w->mean) * w->alpha;
        float y = x - w->mean;
        float a = fabsf(y);
        w->peak = a > w->peak ? a : w->peak * w->decay;
        float thr = w->hyst * w->peak;
        if (thr < WAV_THR_FLOOR) thr = WAV_THR_FLOOR;
        int ns = w->sch;
        if (!w->sch && y > thr) ns = 1;
        else if (w->sch && y < -thr) ns = 0;
        if (ns != w->sch) {
            float lvl = ns ? thr : -thr;
            double frac = 1.0;
            float dy = y - w->yprev;
            if (i > 0 && dy != 0.0f) {
                frac = (double)(lvl - w->yprev) / (double)dy;
                if (frac < 0.0) frac = 0.0;
                if (frac > 1.0) frac = 1.0;
            }
            double pos = (i > 0 ? (double)(i - 1) : 0.0) + (i > 0 ? frac : 0.0);
            int64_t ets = (int64_t)llround(pos * w->t_per_frame);
            int old = w->sch;
            w->sch = ns;
            w->yprev = y;
            int64_t dur = ets - w->last_edge;
            if (dur > 0) {
                w->last_edge = ets;
                t->ear = old;
                t->remain = (uint64_t)dur;
                return 1;
            }
            continue;
        }
        w->yprev = y;
    }
    if (!w->tail_done) {
        w->tail_done = 1;
        int64_t total = (int64_t)llround((double)w->frames * w->t_per_frame);
        int64_t dur = total - w->last_edge;
        if (dur > 0) {
            t->ear = w->sch;
            t->remain = (uint64_t)dur;
            return 1;
        }
    }
    return 0;
}
