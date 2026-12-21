/* machine.c - ZX Spectrum 48K: memory map, contention, ports, frame loop. */
#include "machine_internal.h"
#include "zxmachine.h"
#include <ctype.h>

/* ----------------------------------------------------------------- memory */
static inline uint8_t mem_read(const ZXMachine *m, uint16_t a)
{
    if (a < 0x4000) return m->trdos_paged ? m->trdos_rom[a] : m->rom48[a];
    return m->ram[a - 0x4000];
}

void zx_machine_write(ZXMachine *m, uint16_t a, uint8_t v)
{
    if (a < 0x4000) return;
    if (a < 0x5B00) zx_video_fetch_to(m, m->cpu.tstates);
    m->ram[a - 0x4000] = v;
}

uint8_t zx_machine_peek(const ZXMachine *m, uint16_t a) { return mem_read(m, a); }
void zx_machine_poke(ZXMachine *m, uint16_t a, uint8_t v) { zx_machine_write(m, a, v); }
Z80 *zx_machine_cpu(ZXMachine *m) { return &m->cpu; }
uint16_t zx_machine_pc(const ZXMachine *m) { return m->cpu.pc; }
uint32_t zx_machine_frame_tstate(const ZXMachine *m) { return m->cpu.tstates; }

uint64_t zx_machine_abs(const ZXMachine *m) { return m->frame_base + m->cpu.tstates; }

static uint8_t cb_fetch(void *ctx, uint16_t a)
{
    ZXMachine *m = (ZXMachine *)ctx;
    if (m->have_trdos) {
        if (!m->trdos_paged) { if ((a >> 8) == 0x3D) m->trdos_paged = 1; }
        else if (a >= 0x4000) m->trdos_paged = 0;
    }
    return mem_read(m, a);
}
static uint8_t cb_read(void *ctx, uint16_t a) { return mem_read((ZXMachine *)ctx, a); }
static void cb_write(void *ctx, uint16_t a, uint8_t v) { zx_machine_write((ZXMachine *)ctx, a, v); }

static uint32_t cb_delay(void *ctx, uint16_t a, uint32_t t)
{
    if ((a & 0xC000) != 0x4000) return 0;
    const ZXMachine *m = (const ZXMachine *)ctx;
    return t < sizeof m->contention ? m->contention[t] : 0;
}

/* ------------------------------------------------------------------ audio */
float zx_machine_compute_level(const ZXMachine *m)
{
    float l = 0;
    if (m->last_fe & 0x10) l += 0.5f;
    if (m->last_fe & 0x08) l += 0.08f;
    if (m->tape_sound && m->tape && zx_tape_is_playing(m->tape) && zx_tape_ear(m->tape)) l += 0.12f;
    return l;
}

void zx_machine_update_audio_level(ZXMachine *m, uint64_t abs_t)
{
    zx_audio_level(m, abs_t, zx_machine_compute_level(m));
}

/* ------------------------------------------------------------------- tape */
void zx_machine_tape_sync(ZXMachine *m, uint64_t t)
{
    if (!m->tape) return;
    uint64_t last = m->tape_last;
    if (t <= last) return;
    m->tape_last = t;
    if (!zx_tape_is_playing(m->tape)) return;
    uint64_t delta = t - last;
    if (!m->tape_sound) {
        while (delta) {
            uint32_t chunk = delta > (1u << 30) ? (1u << 30) : (uint32_t)delta;
            zx_tape_advance(m->tape, chunk);
            delta -= chunk;
        }
        return;
    }
    uint64_t pos = last;
    while (delta > 0 && zx_tape_is_playing(m->tape)) {
        uint32_t chunk = delta > (1u << 30) ? (1u << 30) : (uint32_t)delta, el = 0;
        int changed = zx_tape_next_edge(m->tape, chunk, &el);
        pos += el; delta -= el;
        if (changed) zx_machine_update_audio_level(m, pos);
        else if (el < chunk) break;
    }
    zx_machine_update_audio_level(m, pos);
}

static int ear_input(const ZXMachine *m)
{
    return m->tape && zx_tape_is_playing(m->tape) ? zx_tape_ear(m->tape) : 0;
}

/* ------------------------------------------------------------------ ports */
static uint8_t ula_read(ZXMachine *m, uint16_t port)
{
    uint64_t t = zx_machine_abs(m);
    zx_machine_tape_sync(m, t);
    m->fe_reads++;
    uint8_t v = 0x1F;
    unsigned hi = port >> 8;
    for (int r = 0; r < 8; r++)
        if (!(hi & (1u << r))) v &= (uint8_t)~(m->keys[r] | m->script_keys[r]);
    v &= 0x1F;
    int ear = ear_input(m);
    if (m->issue3) ear |= (m->last_fe >> 4) & 1;
    else ear |= ((m->last_fe >> 4) | (m->last_fe >> 3)) & 1;
    return (uint8_t)(v | 0xA0 | (ear << 6));
}

/* The ULA drives the data bus during the whole I/O read cycle; the CPU latches
 * it at the end of the last T-state of the cycle. The in-callback runs after
 * the first phase, so replay the remaining phases (and their contention, see
 * z80.h) to find the T-state at which the data bus is sampled. */
static uint32_t io_sample_time(const ZXMachine *m, uint16_t port)
{
    uint32_t t = m->cpu.tstates;
    int hi_cont = (port & 0xC000) == 0x4000;
    if (hi_cont && (port & 1)) {
        for (int i = 0; i < 3; i++) t += cb_delay((void *)m, port, t) + 1;
    } else if (hi_cont || !(port & 1)) {
        t += cb_delay((void *)m, hi_cont ? port : (uint16_t)(0x4000 | (port & 0x3FFF)), t) + 3;
    } else {
        t += 3;
    }
    return t - 1;     /* last T-state of the cycle */
}

static uint8_t cb_in(void *ctx, uint16_t port)
{
    ZXMachine *m = (ZXMachine *)ctx;
    if (m->trdos_paged && zx_beta_handles_port(port))
        return zx_beta_in(m->beta, port, zx_machine_abs(m));
    if (!(port & 1)) return ula_read(m, port);
    if (m->kempston_enabled && !(port & 0x20)) return m->kempston;
    return zx_video_floating_bus(m, io_sample_time(m, port));
}

static void cb_out(void *ctx, uint16_t port, uint8_t v)
{
    ZXMachine *m = (ZXMachine *)ctx;
    if (m->trdos_paged && zx_beta_handles_port(port)) {
        zx_beta_out(m->beta, port, v, zx_machine_abs(m));
        return;
    }
    if (port & 1) return;
    uint32_t t = m->cpu.tstates;
    if ((v & 7) != m->border) {
        zx_video_border_event(m, t);
        m->border = v & 7;
    }
    uint8_t old = m->last_fe;
    m->last_fe = v;
    zx_rec_out(m, zx_machine_abs(m), v);
    if ((old ^ v) & 0x18) zx_machine_update_audio_level(m, zx_machine_abs(m));
}

/* ----------------------------------------------------------- lifecycle */
ZXMachine *zx_machine_create(const uint8_t *rom48)
{
    ZXMachine *m = (ZXMachine *)calloc(1, sizeof *m);
    if (!m) return NULL;
    memcpy(m->rom48, rom48, 16384);
    Z80Bus bus = { .ctx = m, .fetch = cb_fetch, .read = cb_read, .write = cb_write,
                   .in = cb_in, .out = cb_out, .mem_delay = cb_delay };
    z80_init(&m->cpu, &bus);
    static const uint8_t pattern[8] = { 6, 5, 4, 3, 2, 1, 0, 0 };
    for (int y = 0; y < 192; y++)
        for (int x = 0; x < 128; x++)
            m->contention[ZX_CONTENTION_START + y * 224 + x] = pattern[x & 7];
    m->beta = zx_beta_create();
    m->kempston_enabled = 1;
    m->issue3 = 1;
    m->fast_load = 1;
    m->auto_tape = 1;
    m->auto_trdos = 1;
    m->autotype_step = -1;
    m->border = 7;
    m->audio_rate = 48000;
    zx_rec_init(m);
    zx_video_init(m);
    zx_audio_init(m);
    zx_audio_reset(m, 0);
    zx_machine_reset_internal(m, 0);
    return m;
}

void zx_machine_free(ZXMachine *m)
{
    if (!m) return;
    if (m->tape) zx_tape_free(m->tape);
    if (m->beta) zx_beta_free(m->beta);
    zx_rec_free(m);
    zx_audio_free(m);
    free(m);
}

void zx_machine_reset_internal(ZXMachine *m, int trdos)
{
    z80_reset(&m->cpu);
    m->frame_base += m->cpu.tstates;
    m->cpu.tstates = 0;
    m->cpu.data_bus = 0xFF;
    m->cpu.int_line = 0;
    m->trdos_paged = (trdos && m->have_trdos) ? 1 : 0;
    m->last_fe = (uint8_t)(m->border & 7);
    zx_beta_reset(m->beta);
    zx_video_seek(m, 0);
    m->cur_level = zx_machine_compute_level(m);
    zx_audio_reset(m, zx_machine_abs(m));
    m->tape_last = zx_machine_abs(m);
    m->auto_started = 0;
    zx_rec_reset(m);
}

void zx_machine_reset(ZXMachine *m) { zx_machine_reset_internal(m, 0); }
void zx_machine_reset_trdos(ZXMachine *m) { zx_machine_reset_internal(m, 1); }

int zx_machine_load_trdos_rom(ZXMachine *m, const uint8_t *rom, size_t len)
{
    if (!rom || len != 16384) return 0;
    memcpy(m->trdos_rom, rom, 16384);
    m->have_trdos = 1;
    return 1;
}
int  zx_machine_has_trdos(const ZXMachine *m) { return m->have_trdos; }
int  zx_machine_trdos_paged(const ZXMachine *m) { return m->trdos_paged; }
void zx_machine_set_auto_trdos(ZXMachine *m, int on) { m->auto_trdos = on != 0; }
void zx_machine_set_kempston_enabled(ZXMachine *m, int on) { m->kempston_enabled = on != 0; }
void zx_machine_set_issue3(ZXMachine *m, int on) { m->issue3 = on != 0; }

uint64_t zx_machine_frame_count(const ZXMachine *m) { return m->frames; }
const uint8_t *zx_machine_framebuffer(const ZXMachine *m) { return m->fb; }
uint8_t zx_machine_border(const ZXMachine *m) { return m->border; }

void zx_machine_key(ZXMachine *m, int row, int bit, int pressed)
{
    if (row < 0 || row > 7 || bit < 0 || bit > 4) return;
    if (pressed) m->keys[row] |= (uint8_t)(1u << bit); else m->keys[row] &= (uint8_t)~(1u << bit);
}
void zx_machine_release_all_keys(ZXMachine *m) { memset(m->keys, 0, sizeof m->keys); }

/* ------------------------------------------------------- auto-type LOAD "" */
/* Chords: {row, bit, row2, bit2}; row2 = 0xFF for a single key. K-mode J = LOAD,
 * SYMBOL SHIFT+P = ", ENTER. */
static const uint8_t autotype_chords[][4] = {
    { 6, 3, 0xFF, 0 },        /* J            */
    { 7, 1, 5, 0 },           /* SYMBOL + P   */
    { 7, 1, 5, 0 },           /* SYMBOL + P   */
    { 6, 0, 0xFF, 0 },        /* ENTER        */
};
#define AUTOTYPE_HOLD 3       /* frames a chord is held                          */
#define AUTOTYPE_GAP  6       /* frames released; the ROM needs >= 5 for a repeat */

void zx_machine_set_auto_load(ZXMachine *m, int on) { m->auto_load = on != 0; }

void zx_machine_start_autoload(ZXMachine *m)
{
    zx_machine_reset_internal(m, 0);
    memset(m->script_keys, 0, sizeof m->script_keys);
    m->autotype_step = 0;
    m->autotype_down = 0;
    m->autotype_since = m->frames;
}

/* The ROM is ready for input once it has cleared RAM and its interrupt counter
 * (FRAMES, 23672) is running from zero; fall back to a fixed delay. */
static int rom_ready(ZXMachine *m, uint64_t elapsed)
{
    if (elapsed < 25) return 0;
    if (elapsed >= 250) return 1;
    uint32_t frames = m->ram[23672 - 0x4000] | (m->ram[23673 - 0x4000] << 8) | ((uint32_t)m->ram[23674 - 0x4000] << 16);
    return frames >= 10 && frames < 250;
}

static void autotype_tick(ZXMachine *m)
{
    if (m->autotype_step < 0) return;
    uint64_t elapsed = m->frames - m->autotype_since;
    if (m->autotype_down) {
        if (elapsed < AUTOTYPE_HOLD) return;
        memset(m->script_keys, 0, sizeof m->script_keys);
        m->autotype_down = 0;
        m->autotype_since = m->frames;
        if (++m->autotype_step >= (int)(sizeof autotype_chords / sizeof autotype_chords[0])) m->autotype_step = -1;
        return;
    }
    if (m->autotype_step == 0) { if (!rom_ready(m, elapsed)) return; }
    else if (elapsed < AUTOTYPE_GAP) return;
    const uint8_t *c = autotype_chords[m->autotype_step];
    m->script_keys[c[0]] |= (uint8_t)(1u << c[1]);
    if (c[2] != 0xFF) m->script_keys[c[2]] |= (uint8_t)(1u << c[3]);
    m->autotype_down = 1;
    m->autotype_since = m->frames;
}
void zx_machine_kempston(ZXMachine *m, uint8_t s) { m->kempston = s & 0x1F; }

void zx_machine_set_audio_rate(ZXMachine *m, int rate) { zx_audio_set_rate(m, rate, zx_machine_abs(m)); }
void zx_machine_set_tape_sound(ZXMachine *m, int on)
{
    m->tape_sound = on != 0;
    zx_machine_update_audio_level(m, zx_machine_abs(m));
}

ZXTape *zx_machine_tape(ZXMachine *m) { return m->tape; }
ZXBeta *zx_machine_beta(ZXMachine *m) { return m->beta; }
void zx_machine_eject_tape(ZXMachine *m)
{
    if (m->tape) { zx_tape_free(m->tape); m->tape = NULL; }
    m->auto_started = 0;
    zx_machine_update_audio_level(m, zx_machine_abs(m));
}
void zx_machine_set_fast_load(ZXMachine *m, int on) { m->fast_load = on != 0; }
void zx_machine_set_auto_tape(ZXMachine *m, int on) { m->auto_tape = on != 0; }

/* -------------------------------------------------------------- fast load */
static uint8_t cp1_flags(uint8_t a)
{
    uint8_t res = (uint8_t)(a - 1);
    uint8_t f = (uint8_t)((res & 0x80) | (res == 0 ? 0x40 : 0) | ((a ^ 1 ^ res) & 0x10) | 2);
    if (((a ^ 1) & (a ^ res)) & 0x80) f |= 4;
    if (a < 1) f |= 1;
    return f;
}

/* Emulates the ROM's LD-BYTES (entered at 0x056B, i.e. after its prologue):
 * returns 1 if the call was completed from the tape's next standard block. */
int zx_machine_tape_trap(ZXMachine *m)
{
    Z80 *c = &m->cpu;
    const uint8_t *data; size_t len;
    zx_machine_tape_sync(m, zx_machine_abs(m));
    if (!m->tape || zx_tape_is_playing(m->tape)) return 0;
    if (!zx_tape_take_data_block(m->tape, &data, &len)) return 0;

    uint8_t expect = (uint8_t)(c->af_ >> 8);
    int load = c->af_ & 1;
    uint16_t de = c->de, ix = c->ix;
    uint8_t parity = 0, a, f;
    int ok = 0;
    if (len == 0) { a = 0xFF; f = 0; goto done; }
    parity = data[0];
    if (data[0] != expect) {          /* ROM: XOR L; RET NZ (carry reset) */
        a = expect ^ data[0];
        f = (uint8_t)((a & 0x80) | (a & 0x28));
        goto done;
    }
    {
        size_t pos = 1;
        int fail = 0;
        while (de) {
            if (pos >= len) { fail = 1; break; }          /* tape ran out: edge time-out */
            uint8_t b = data[pos++];
            if (load) {
                zx_machine_write(m, ix, b);
            } else if (mem_read(m, ix) != b) {
                fail = 1; parity = 0xFF; break;
            }
            parity ^= b;
            ix++; de--;
        }
        if (!fail) {
            if (pos >= len) fail = 1;
            else parity ^= data[pos];
        }
        if (fail) { a = parity ? parity : 0xFF; f = 0; goto done; }
        ok = parity == 0;
        a = parity;
        f = cp1_flags(a);
    }
done:
    if (!ok && (f & 1)) f &= (uint8_t)~1;
    c->ix = ix; c->de = de;
    c->af = (uint16_t)((a << 8) | f);
    c->hl = (uint16_t)((parity << 8) | (c->hl & 0xFF));
    c->pc = (uint16_t)(mem_read(m, c->sp) | (mem_read(m, (uint16_t)(c->sp + 1)) << 8));
    c->sp += 2;
    c->wz = c->pc;
    return 1;
}

/* ------------------------------------------------------------- frame loop */
static void run_to(ZXMachine *m, uint32_t limit)
{
    Z80 *c = &m->cpu;
    while (c->tstates < limit) {
        if (c->pc == ZX_ROM_SA_BYTES && !m->trdos_paged && zx_rec_sa_bytes(m)) continue;
        if (c->pc == ZX_ROM_SA_RET && m->rec.capturing && !m->rec.manual && !m->trdos_paged) zx_rec_sa_end(m);
        if (c->pc == 0x056B && !m->trdos_paged && m->tape) {
            int handled = 0;
            if (m->fast_load && !zx_tape_is_playing(m->tape)) handled = zx_machine_tape_trap(m);
            if (!handled && m->auto_tape && !zx_tape_is_playing(m->tape) && !zx_tape_at_end(m->tape)) {
                zx_machine_tape_sync(m, zx_machine_abs(m));
                zx_tape_play(m->tape);
                m->auto_started = 1;
                m->last_poll_frame = m->frames;
            }
            if (handled) continue;
        }
        z80_step(c);
    }
}

void zx_machine_run_frame(ZXMachine *m)
{
    Z80 *c = &m->cpu;
    m->fe_reads = 0;
    if (c->tstates < ZX_INT_LENGTH) {
        z80_set_int(c, 1);
        run_to(m, ZX_INT_LENGTH);
        z80_set_int(c, 0);
    } else {
        z80_set_int(c, 0);
    }
    run_to(m, ZX_TSTATES_PER_FRAME);

    uint64_t end = m->frame_base + ZX_TSTATES_PER_FRAME;
    zx_video_end_frame(m);
    zx_machine_tape_sync(m, end);
    zx_audio_end_frame(m, end);
    zx_beta_sync(m->beta, end);
    zx_rec_end_frame(m, end);
    m->frame_base = end;
    c->tstates -= ZX_TSTATES_PER_FRAME;
    m->frames++;
    autotype_tick(m);

    /* auto-tape: stop when the program no longer polls the EAR input */
    if (m->fe_reads >= 100) m->last_poll_frame = m->frames;
    if (m->auto_started && m->tape) {
        if (!zx_tape_is_playing(m->tape)) m->auto_started = 0;
        else if (m->frames - m->last_poll_frame > 100) { zx_tape_stop(m->tape); m->auto_started = 0; }
    }
}
