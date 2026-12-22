/*
 * nesmachine.h - NES / Famicom. CONTRACT HEADER: the front ends use only this.
 *
 * The PPU is emulated dot by dot in step with every CPU bus access, so writes
 * to scroll, palette and emphasis registers land where the beam is.
 *
 * Framebuffer: NES_SCREEN_W x NES_SCREEN_H uint16_t pixels.
 *   bits 0-5  colour (hue in 0-3, level in 4-5), greyscale already applied
 *   bits 6-8  emphasis, as the raw PPUMASK bits 5-7 (bit 6 = PPUMASK bit 5)
 * PAL and Dendy swap the meaning of the red and green emphasis bits; the
 * palette and signal functions below take the region and account for that.
 */
#ifndef NESMACHINE_H
#define NESMACHINE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NES_SCREEN_W        256
#define NES_SCREEN_H        240
#define NES_PALETTE_SIZE    512
#define NES_PIXEL_MASK      0x1FF

typedef enum { NES_REGION_AUTO = 0, NES_REGION_NTSC = 1, NES_REGION_PAL = 2, NES_REGION_DENDY = 3 } NESRegion;

typedef struct NESMachine NESMachine;

NESMachine *nes_machine_create(void);
void        nes_machine_free(NESMachine *m);

/* ---- cartridge ----------------------------------------------------------- */
/* Loads a .nes image (iNES / NES 2.0) or a .zip holding one, then powers on.
 * filename is used for region detection (for a zip, the inner name is). With
 * region AUTO the order is: NES 2.0 header, name tag ("(Europe)", "(E)",
 * "(PAL)", ...; not if USA/Japan/World is named too), iNES TV bit, NTSC.
 * Returns 1 on success. On failure the machine is unchanged and err says why
 * (for an unsupported mapper, its number). */
int nes_machine_load_rom(NESMachine *m, const uint8_t *data, size_t len, const char *filename,
                         NESRegion region, char *err, size_t errlen);

typedef struct NESCartInfo {
    int       mapper, submapper;
    uint32_t  prg_rom, chr_rom, prg_ram, chr_ram;    /* bytes; prg_ram includes battery RAM */
    int       battery;
    int       nes20;
    uint32_t  crc32;                 /* of PRG ROM followed by CHR ROM */
    NESRegion region;                /* detected, before any override */
    char      name[256];             /* file name inside a zip, else filename */
} NESCartInfo;
int nes_machine_cart_info(const NESMachine *m, NESCartInfo *info);     /* 0 if no cartridge */
/* Describes an image without a machine. */
int nes_rom_info(const uint8_t *data, size_t len, const char *filename, NESCartInfo *info,
                 char *err, size_t errlen);

void      nes_machine_power(NESMachine *m);          /* power cycle; battery RAM is kept */
void      nes_machine_reset(NESMachine *m);          /* reset button */
/* Changing the region power-cycles the machine. AUTO = the detected one. */
void      nes_machine_set_region(NESMachine *m, NESRegion r);
NESRegion nes_machine_region(const NESMachine *m);   /* the one in use, never AUTO */

/* ---- running ------------------------------------------------------------- */
/* Runs until the next frame is complete (end of the last visible line).
 * Without a cartridge it produces a black frame and silence. */
void     nes_machine_run_frame(NESMachine *m);
uint64_t nes_machine_frame_count(const NESMachine *m);
/* Average duration of a frame in seconds for a region (NTSC with rendering on). */
double   nes_region_frame_seconds(NESRegion r);

const uint16_t *nes_machine_framebuffer(const NESMachine *m);
typedef struct NESFrameInfo {
    NESRegion region;
    int       phase;                 /* 0..11: subcarrier phase of dot (0,0), in 1/12 cycles */
    int       samples_per_dot;       /* 8 NTSC, 10 PAL/Dendy (12 samples = one subcarrier cycle) */
    int       phase_per_line;        /* phase advance from one line to the next, mod 12 */
    int       first_line_odd;        /* PAL V-switch: 1 if line 0 is an "odd" (-V) line */
    double    pixel_aspect;          /* width / height of a dot: 8/7 NTSC, 1.3862 PAL/Dendy */
} NESFrameInfo;
void nes_machine_frame_info(const NESMachine *m, NESFrameInfo *info);

/* ---- colour -------------------------------------------------------------- */
/* Composite signal levels, normalised so that 0 = black ($1D) and 1 = white ($20).
 * low/high: the two voltages of the square wave for each level 0..3; hue 0 is
 * constant high, hue 13 constant low, hues 14 and 15 are black.
 * attenuation: factor applied while an emphasis bit attenuates the signal. */
typedef struct NESSignalLevels { float low[4], high[4], attenuation; } NESSignalLevels;
void nes_signal_levels(NESSignalLevels *out);
/* Value of sample `phase` (0..11, any integer accepted) for a framebuffer pixel. */
float nes_signal_sample(uint16_t pixel, int phase, NESRegion region);
/* 512 sRGB-encoded colours (3 floats each, 0..1), decoded from that signal. */
void nes_palette_rgb(NESRegion region, float *rgb);

/* ---- input --------------------------------------------------------------- */
enum { NES_PAD_A = 1, NES_PAD_B = 2, NES_PAD_SELECT = 4, NES_PAD_START = 8,
       NES_PAD_UP = 16, NES_PAD_DOWN = 32, NES_PAD_LEFT = 64, NES_PAD_RIGHT = 128 };
void nes_machine_set_pad(NESMachine *m, int port, uint8_t buttons);    /* port 0 or 1 */

/* ---- audio: mono float samples in [-1,1] ---------------------------------- */
void   nes_machine_set_audio_rate(NESMachine *m, int sample_rate);     /* default 48000 */
size_t nes_machine_audio_read(NESMachine *m, float *out, size_t max);

/* ---- battery RAM ---------------------------------------------------------- */
/* Size in bytes, 0 without a battery. */
size_t nes_machine_battery_size(const NESMachine *m);
size_t nes_machine_battery_read(const NESMachine *m, uint8_t *out, size_t cap);
/* Call right after load_rom. Clears the dirty flag. Returns 0 on a size mismatch. */
int    nes_machine_battery_write(NESMachine *m, const uint8_t *data, size_t len);
/* Changed since the last call with clear = 1? */
int    nes_machine_battery_dirty(NESMachine *m, int clear);

/* ---- save states (.nesstate) ---------------------------------------------- */
/* Exact and versioned, taken between frames. A state names its ROM (CRC and
 * name) but does not contain it. Pads are not part of the state. */
#define NES_THUMB_PNG 1
typedef struct NESStateMeta {
    const char    *title;            /* UTF-8, may be NULL */
    uint64_t       created;          /* Unix time, 0 = unknown */
    uint32_t       thumb_format;     /* 0 = none */
    const uint8_t *thumb;
    size_t         thumb_len;
} NESStateMeta;
/* Returns the size needed; writes only if cap is large enough. 0 on failure. */
size_t nes_machine_save_state(NESMachine *m, const NESStateMeta *meta, uint8_t *out, size_t cap);
/* The matching ROM must be loaded. The machine is unchanged on failure. The
 * region of the state is restored too. */
int    nes_machine_load_state(NESMachine *m, const uint8_t *data, size_t len, char *err, size_t errlen);

typedef struct NESStateInfo {        /* pointers refer into the data; not NUL-terminated */
    uint32_t       version;
    uint64_t       created, frames;
    NESRegion      region;
    uint32_t       rom_crc32;
    const char    *rom_name;  size_t rom_name_len;
    const char    *title;     size_t title_len;
    uint32_t       thumb_format;
    const uint8_t *thumb;     size_t thumb_len;
} NESStateInfo;
int nes_state_read_info(const uint8_t *data, size_t len, NESStateInfo *info, char *err, size_t errlen);

/* ---- debug / tests ---------------------------------------------------------- */
struct M6502;
uint8_t       nes_machine_peek(const NESMachine *m, uint16_t addr);    /* no side effects */
void          nes_machine_poke(NESMachine *m, uint16_t addr, uint8_t value);   /* RAM and PRG RAM only */
struct M6502 *nes_machine_cpu(NESMachine *m);
/* One CPU instruction (for traces). */
void          nes_machine_step(NESMachine *m);
/* CPU cycles since power-on, DMA included; PPU beam position. */
uint64_t      nes_machine_cycles(const NESMachine *m);
void          nes_machine_beam(const NESMachine *m, int *scanline, int *dot);

#ifdef __cplusplus
}
#endif
#endif
