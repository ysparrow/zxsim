/* media.c - zx_machine_load_file dispatch (tape, disk, snapshot, zip). */
#include "machine_internal.h"
#include <ctype.h>

static int ext_is(const char *name, const char *ext)
{
    const char *dot = name ? strrchr(name, '.') : NULL;
    if (!dot) return 0;
    const char *a = dot + 1;
    while (*a && *ext && tolower((unsigned char)*a) == *ext) { a++; ext++; }
    return !*a && !*ext;
}

static int load_one(ZXMachine *m, const uint8_t *data, size_t len, const char *name, char *err, size_t el, int depth)
{
    if (err && el) err[0] = 0;
    if (ext_is(name, "zip")) {
        if (depth) { zxm_set_err(err, el, "Nested ZIP archives are not supported"); return 0; }
        char inner[256]; size_t ilen = 0;
        uint8_t *buf = zx_zip_extract_best(data, len, inner, sizeof inner, err, el, &ilen);
        if (!buf) return 0;
        int r = load_one(m, buf, ilen, inner, err, el, depth + 1);
        free(buf);
        return r;
    }
    if (ext_is(name, "tap") || ext_is(name, "tzx") || ext_is(name, "wav") || ext_is(name, "csw")) {
        ZXTapeFormat fmt = ext_is(name, "tap") ? ZX_TAPE_TAP : ext_is(name, "tzx") ? ZX_TAPE_TZX
                         : ext_is(name, "wav") ? ZX_TAPE_WAV : ZX_TAPE_AUTO;
        ZXTape *t = zx_tape_open(data, len, fmt, err, el);
        if (!t) return 0;
        if (m->tape) zx_tape_free(m->tape);
        m->tape = t;
        m->auto_started = 0;
        m->tape_last = zx_machine_abs(m);
        if (m->auto_load) zx_machine_start_autoload(m);
        return 1;
    }
    if (ext_is(name, "trd") || ext_is(name, "scl")) {
        if (!zx_beta_insert(m->beta, 0, data, len, name, err, el)) return 0;
        if (m->auto_trdos) {
            if (m->have_trdos) zx_machine_reset_internal(m, 1);
            else zxm_set_err(err, el, "Disk inserted, but no TR-DOS ROM is loaded (roms/trdos.rom)");
        }
        return 1;
    }
    if (ext_is(name, "zxstate")) return zx_machine_load_state(m, data, len, err, el);
    if (ext_is(name, "sna")) return zx_snapshot_load_sna(m, data, len, err, el);
    if (ext_is(name, "z80")) return zx_snapshot_load_z80(m, data, len, err, el);
    zxm_set_err(err, el, "Unsupported file type (expected tap, tzx, wav, trd, scl, sna, z80, zxstate or zip)");
    return 0;
}

int zx_machine_load_file(ZXMachine *m, const uint8_t *data, size_t len, const char *filename, char *err, size_t errlen)
{
    return load_one(m, data, len, filename, err, errlen, 0);
}
