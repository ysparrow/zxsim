/* TEMPORARY STUB of zxmachine.h so the app can be built before the real
 * machine exists. Draws a moving border-stripe test pattern and a tone.
 * The machine implementation replaces this file entirely. */
#include "zxmachine.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

struct ZXMachine {
    uint8_t fb[ZX_SCREEN_W * ZX_SCREEN_H];
    uint64_t frames;
    int rate;
    double phase;
    uint8_t keys[8];
};

ZXMachine *zx_machine_create(const uint8_t *rom48) { (void)rom48; ZXMachine *m = calloc(1, sizeof *m); m->rate = 48000; return m; }
void zx_machine_free(ZXMachine *m) { free(m); }
void zx_machine_reset(ZXMachine *m) { m->frames = 0; }
int  zx_machine_load_trdos_rom(ZXMachine *m, const uint8_t *r, size_t l) { (void)m; (void)r; return l == 16384; }

void zx_machine_run_frame(ZXMachine *m) {
    int any = 0; for (int i = 0; i < 8; i++) any |= m->keys[i];
    for (int y = 0; y < ZX_SCREEN_H; y++)
        for (int x = 0; x < ZX_SCREEN_W; x++) {
            int paper = x >= ZX_BORDER_LEFT && x < ZX_BORDER_LEFT + 256 && y >= ZX_BORDER_TOP && y < ZX_BORDER_TOP + 192;
            uint8_t c;
            if (paper) c = (uint8_t)((((x - ZX_BORDER_LEFT) >> 5) & 7) | (((y - ZX_BORDER_TOP) / 96) << 3));
            else c = (uint8_t)(((y + m->frames) >> 2) & 7);
            if (paper && any && ((x ^ y) & 1)) c = 7;
            m->fb[y * ZX_SCREEN_W + x] = c;
        }
    m->frames++;
}
uint64_t zx_machine_frame_count(const ZXMachine *m) { return m->frames; }
const uint8_t *zx_machine_framebuffer(const ZXMachine *m) { return m->fb; }
void zx_machine_key(ZXMachine *m, int row, int bit, int p) { if (row < 0 || row > 7) return; if (p) m->keys[row] |= 1 << bit; else m->keys[row] &= ~(1 << bit); }
void zx_machine_release_all_keys(ZXMachine *m) { memset(m->keys, 0, 8); }
void zx_machine_kempston(ZXMachine *m, uint8_t s) { (void)m; (void)s; }
void zx_machine_set_audio_rate(ZXMachine *m, int r) { m->rate = r; }
size_t zx_machine_audio_read(ZXMachine *m, float *out, size_t max) {
    size_t n = (size_t)(m->rate / 50); if (n > max) n = max;
    for (size_t i = 0; i < n; i++) { out[i] = (sin(m->phase) > 0 ? 0.05f : -0.05f); m->phase += 2 * M_PI * 440.0 / m->rate; }
    return n;
}
void zx_machine_set_tape_sound(ZXMachine *m, int on) { (void)m; (void)on; }
int zx_machine_load_file(ZXMachine *m, const uint8_t *d, size_t l, const char *f, char *err, size_t el) {
    (void)m; (void)d; (void)l; (void)f; if (err && el) { strncpy(err, "stub machine", el - 1); err[el - 1] = 0; } return 0;
}
ZXTape *zx_machine_tape(ZXMachine *m) { (void)m; return NULL; }
ZXBeta *zx_machine_beta(ZXMachine *m) { (void)m; return NULL; }
void zx_machine_eject_tape(ZXMachine *m) { (void)m; }
void zx_machine_set_fast_load(ZXMachine *m, int on) { (void)m; (void)on; }
void zx_machine_set_auto_tape(ZXMachine *m, int on) { (void)m; (void)on; }
