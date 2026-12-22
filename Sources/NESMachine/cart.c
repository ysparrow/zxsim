/* cart.c - .nes (iNES / NES 2.0) parsing, default mapper behaviour, bank helpers. */
#include <stdio.h>
#include "nes_internal.h"
#include "zxarchive.h"

#define MAX_ROM (64u * 1024u * 1024u)

static void set_err(char *err, size_t el, const char *msg) { if (err && el) snprintf(err, el, "%s", msg); }

static uint32_t crc32_add(uint32_t crc, const uint8_t *p, size_t n)
{
    static const uint32_t nibble[16] = {
        0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C,
        0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C, 0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C };
    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        crc = (crc >> 4) ^ nibble[crc & 15];
        crc = (crc >> 4) ^ nibble[crc & 15];
    }
    return ~crc;
}

/* ------------------------------------------------------------------ region */
/* Looks at the comma-separated items of every "(...)" group in the name. */
static NESRegion region_from_name(const char *name)
{
    static const char *const ntsc[] = { "usa", "u", "japan", "j", "world", "w", "ju", "uj", "ue", "jue", "ntsc" };
    static const char *const pal[] = { "europe", "e", "pal", "germany", "france", "spain", "italy",
                                       "sweden", "australia", "netherlands", "g", "f" };
    int found_pal = 0;
    for (const char *p = strchr(name, '('); p; p = strchr(p + 1, '(')) {
        const char *q = p + 1;
        while (*q && *q != ')') {
            char item[16];
            size_t n = 0, over = 0;
            while (*q == ' ') q++;
            for (; *q && *q != ',' && *q != ')'; q++) {
                char ch = *q >= 'A' && *q <= 'Z' ? (char)(*q - 'A' + 'a') : *q;
                if (n < sizeof item - 1) item[n++] = ch; else over = 1;
            }
            while (n && item[n - 1] == ' ') n--;
            item[n] = 0;
            if (*q == ',') q++;
            if (over) continue;
            for (size_t i = 0; i < sizeof ntsc / sizeof *ntsc; i++)
                if (!strcmp(item, ntsc[i])) return NES_REGION_NTSC;
            for (size_t i = 0; i < sizeof pal / sizeof *pal; i++)
                if (!strcmp(item, pal[i])) found_pal = 1;
        }
    }
    return found_pal ? NES_REGION_PAL : NES_REGION_AUTO;
}

/* ----------------------------------------------------------------- parsing */
/* NES 2.0 ROM size: a count of units, or (when msb is 15) 2^E * (2M+1) bytes.
 * Returns MAX_ROM + 1 for anything too large. */
static uint32_t rom_size(unsigned lsb, unsigned msb, uint32_t unit)
{
    uint64_t n;
    if (msb == 15) {
        const unsigned e = lsb >> 2, mm = lsb & 3;
        if (e > 26) return MAX_ROM + 1;
        n = ((uint64_t)1 << e) * (mm * 2 + 1);
    } else {
        n = (uint64_t)((msb << 8) | lsb) * unit;
    }
    return n > MAX_ROM ? MAX_ROM + 1 : (uint32_t)n;
}

/* A copy of `size` bytes, repeated up to a multiple of 8K. */
static uint8_t *copy_padded(const uint8_t *src, uint32_t size, uint32_t *out_size)
{
    const uint32_t padded = (size + 0x1FFF) & ~(uint32_t)0x1FFF;
    uint8_t *p = (uint8_t *)malloc(padded);
    if (!p) return NULL;
    for (uint32_t i = 0; i < padded; i += size)
        memcpy(p + i, src, padded - i < size ? padded - i : size);
    *out_size = padded;
    return p;
}

static int parse(NESCart *c, const uint8_t *d, size_t len, const char *name, int info_only,
                 char *err, size_t el)
{
    NESCartInfo *in = &c->info;
    if (len < 16 || memcmp(d, "NES\x1a", 4)) { set_err(err, el, "Not a .nes file (no iNES header)"); return 0; }
    const uint8_t f6 = d[6];
    uint8_t f7 = d[7];
    const int nes20 = (f7 & 0x0C) == 0x08;
    /* Old dumping tools wrote text such as "DiskDude!" over bytes 7-15. */
    const int dirty = !nes20 && ((f7 & 0x0C) != 0 || d[12] || d[13] || d[14] || d[15]);
    if (dirty) f7 = 0;

    uint32_t prg, chr, prg_ram, prg_nv = 0, chr_ram;
    int mapper = (f6 >> 4) | (f7 & 0xF0), submapper = 0;
    if (nes20) {
        mapper |= (d[8] & 0x0F) << 8;
        submapper = d[8] >> 4;
        prg = rom_size(d[4], d[9] & 0x0F, 16384);
        chr = rom_size(d[5], d[9] >> 4, 8192);
        prg_ram = (d[10] & 0x0F) ? 64u << (d[10] & 0x0F) : 0;
        prg_nv = (d[10] >> 4) ? 64u << (d[10] >> 4) : 0;
        chr_ram = ((d[11] & 0x0F) ? 64u << (d[11] & 0x0F) : 0) + ((d[11] >> 4) ? 64u << (d[11] >> 4) : 0);
        prg_ram += prg_nv;
    } else {
        prg = (uint32_t)d[4] * 16384;
        chr = (uint32_t)d[5] * 8192;
        prg_ram = 8192;                     /* the format cannot say: assume 8K */
        chr_ram = 0;
    }
    if (!chr && !chr_ram) chr_ram = 8192;
    if (mapper == 4 && submapper == 1 && !prg_ram) prg_ram = 1024;     /* inside the MMC6 */
    if (mapper == 5 && !nes20) prg_ram = 65536;         /* iNES cannot say: the most there is */

    if (!prg) { set_err(err, el, "The image has no PRG ROM"); return 0; }
    if (prg > MAX_ROM || chr > MAX_ROM) { set_err(err, el, "ROM size in the header is too large"); return 0; }
    const size_t start = 16 + ((f6 & 4) ? 512 : 0);
    if (len < start || len - start < prg || len - start - prg < chr) {
        set_err(err, el, "The file is shorter than its header says (truncated?)");
        return 0;
    }

    in->mapper = mapper;
    in->submapper = submapper;
    in->prg_rom = prg;
    in->chr_rom = chr;
    in->prg_ram = prg_ram;
    in->chr_ram = chr_ram;
    in->battery = (f6 & 2) != 0;
    in->nes20 = nes20;
    in->crc32 = crc32_add(crc32_add(0, d + start, prg), d + start + prg, chr);
    snprintf(in->name, sizeof in->name, "%s", name);

    NESRegion region = NES_REGION_AUTO;
    if (nes20) {
        const int timing = d[12] & 3;
        if (timing == 0) region = NES_REGION_NTSC;
        else if (timing == 1) region = NES_REGION_PAL;
        else if (timing == 3) region = NES_REGION_DENDY;     /* 2 = any: look further */
    }
    if (region == NES_REGION_AUTO) region = region_from_name(name);
    if (region == NES_REGION_AUTO && !nes20 && !dirty && (d[9] & 1)) region = NES_REGION_PAL;
    in->region = region == NES_REGION_AUTO ? NES_REGION_NTSC : region;

    if (info_only) return 1;

    c->ops = nes_mapper_find(mapper);
    if (!c->ops) {
        if (err && el) snprintf(err, el, "Unsupported mapper %d", mapper);
        return 0;
    }
    c->header_mirroring = (uint8_t)((f6 & 8) ? NES_MIRROR_FOUR : (f6 & 1) ? NES_MIRROR_V : NES_MIRROR_H);

    c->prg = copy_padded(d + start, prg, &c->prg_size);
    if (chr) c->chr_rom = copy_padded(d + start + prg, chr, &c->chr_size);
    if (chr_ram) {
        c->chr_ram_size = (chr_ram + 0x1FFF) & ~(uint32_t)0x1FFF;
        c->chr_ram = (uint8_t *)calloc(1, c->chr_ram_size);
    }
    if (prg_ram) {
        c->prg_ram_size = prg_ram;
        c->prg_ram = (uint8_t *)calloc(1, prg_ram);
    }
    if (!c->prg || (chr && !c->chr_rom) || (chr_ram && !c->chr_ram) || (prg_ram && !c->prg_ram)) {
        set_err(err, el, "out of memory");
        return 0;
    }
    if (f6 & 4) {
        c->has_trainer = 1;
        memcpy(c->trainer, d + 16, 512);
    }
    if (chr) {
        c->chr = c->chr_rom;
    } else {
        c->chr = c->chr_ram;
        c->chr_size = c->chr_ram_size;
        c->chr_writable = 1;
    }
    if (in->battery) {
        c->battery_size = prg_nv ? prg_nv : prg_ram;
        /* The MMC5's battery backed chip is the one at bank 0. */
        c->battery_offset = mapper == 5 ? 0 : prg_ram - c->battery_size;
    }
    return 1;
}

int nes_cart_load(NESCart *c, const uint8_t *data, size_t len, const char *filename,
                  int info_only, char *err, size_t errlen)
{
    const char *name = filename ? filename : "";
    const char *slash = strrchr(name, '/'), *back = strrchr(name, '\\');
    if (back && (!slash || back > slash)) slash = back;
    if (slash) name = slash + 1;
    if (!data) { set_err(err, errlen, "no data"); return 0; }

    uint8_t *inner = NULL;
    char inner_name[256];
    if (len >= 4 && !memcmp(data, "PK\x03\x04", 4)) {
        static const char *const exts[] = { "nes" };
        size_t n = 0;
        inner = zx_zip_extract(data, len, exts, 1, inner_name, sizeof inner_name, err, errlen, &n);
        if (!inner) return 0;
        data = inner;
        len = n;
        name = inner_name;
    }
    int ok = parse(c, data, len, name, info_only, err, errlen);
    free(inner);
    if (!ok) nes_cart_free(c);
    return ok;
}

void nes_cart_free(NESCart *c)
{
    free(c->prg);
    free(c->chr_rom);
    free(c->chr_ram);
    free(c->prg_ram);
    memset(c, 0, sizeof *c);
}

void nes_cart_power(NESCart *c)
{
    if (c->chr_ram) memset(c->chr_ram, 0, c->chr_ram_size);
    if (c->prg_ram) {
        /* Battery RAM survives. */
        const uint32_t from = c->battery_offset ? 0 : c->battery_size;
        const uint32_t end = c->battery_offset ? c->battery_offset : c->prg_ram_size;
        if (end > from) memset(c->prg_ram + from, 0, end - from);
        if (c->has_trainer && c->prg_ram_size >= 0x1200) memcpy(c->prg_ram + 0x1000, c->trainer, 512);
    }
    memset(c->vram, 0, sizeof c->vram);
    memset(&c->reg, 0, sizeof c->reg);
    c->ram_map = 0;
    c->ram_enabled = c->ram_writable = 1;
    c->irq = 0;
    nes_cart_prg32(c, 0);
    nes_cart_chr8(c, 0);
    nes_cart_mirror(c, (NESMirroring)c->header_mirroring);
    c->ops->init(c);
}

/* ------------------------------------------------------------------- banks */
static uint32_t bank_offset(uint32_t size, uint32_t bank_size, int bank)
{
    const int count = (int)(size / bank_size);
    if (count <= 0) return 0;
    bank %= count;
    if (bank < 0) bank += count;
    return (uint32_t)bank * bank_size;
}

void nes_cart_prg8(NESCart *c, int slot, int bank) { c->prg_map[slot & 3] = bank_offset(c->prg_size, 0x2000, bank); }
void nes_cart_prg16(NESCart *c, int slot, int bank)
{
    nes_cart_prg8(c, slot * 2, bank * 2);
    nes_cart_prg8(c, slot * 2 + 1, bank * 2 + 1);
}
void nes_cart_prg32(NESCart *c, int bank)
{
    nes_cart_prg16(c, 0, bank * 2);
    nes_cart_prg16(c, 1, bank * 2 + 1);
}
void nes_cart_chr1(NESCart *c, int slot, int bank) { c->chr_map[slot & 7] = bank_offset(c->chr_size, 0x400, bank); }
void nes_cart_chr4(NESCart *c, int slot, int bank)
{
    for (int i = 0; i < 4; i++) nes_cart_chr1(c, slot * 4 + i, bank * 4 + i);
}
void nes_cart_chr8(NESCart *c, int bank)
{
    nes_cart_chr4(c, 0, bank * 2);
    nes_cart_chr4(c, 1, bank * 2 + 1);
}

void nes_cart_mirror(NESCart *c, NESMirroring m)
{
    static const uint16_t maps[5][4] = {
        { 0, 0, 0x400, 0x400 },             /* horizontal */
        { 0, 0x400, 0, 0x400 },             /* vertical */
        { 0, 0, 0, 0 },
        { 0x400, 0x400, 0x400, 0x400 },
        { 0, 0x400, 0x800, 0xC00 },         /* four-screen */
    };
    memcpy(c->nt_map, maps[m], sizeof c->nt_map);
}

/* -------------------------------------------------------- default behaviour */
uint8_t nes_cart_cpu_peek(const NESCart *c, uint16_t addr)
{
    if (addr >= 0x8000) return c->prg[c->prg_map[(addr >> 13) & 3] + (addr & 0x1FFF)];
    if (addr >= 0x6000 && c->ram_enabled && c->prg_ram_size)
        return c->prg_ram[(c->ram_map + (addr & 0x1FFF)) % c->prg_ram_size];
    return 0;
}

uint8_t nes_cart_cpu_read(NESCart *c, uint16_t addr, uint8_t open_bus)
{
    if (addr >= 0x8000) return c->prg[c->prg_map[(addr >> 13) & 3] + (addr & 0x1FFF)];
    if (addr >= 0x6000 && c->ram_enabled && c->prg_ram_size)
        return c->prg_ram[(c->ram_map + (addr & 0x1FFF)) % c->prg_ram_size];
    return open_bus;
}

void nes_cart_ram_write(NESCart *c, uint16_t addr, uint8_t value)
{
    if (!c->ram_enabled || !c->ram_writable || !c->prg_ram_size) return;
    const uint32_t at = (c->ram_map + (addr & 0x1FFF)) % c->prg_ram_size;
    if (c->prg_ram[at] != value && c->battery_size && at >= c->battery_offset) c->battery_dirty = 1;
    c->prg_ram[at] = value;
}

void nes_cart_cpu_write(NESCart *c, uint16_t addr, uint8_t value, uint64_t cycle)
{
    (void)cycle;
    if (addr >= 0x6000 && addr < 0x8000) nes_cart_ram_write(c, addr, value);
}

uint8_t nes_cart_ppu_read(NESCart *c, uint16_t addr, unsigned flags)
{
    (void)flags;
    if (addr < 0x2000) return c->chr[c->chr_map[addr >> 10] + (addr & 0x3FF)];
    return c->vram[c->nt_map[(addr >> 10) & 3] + (addr & 0x3FF)];
}

void nes_cart_ppu_write(NESCart *c, uint16_t addr, uint8_t value, unsigned flags)
{
    (void)flags;
    if (addr >= 0x2000) c->vram[c->nt_map[(addr >> 10) & 3] + (addr & 0x3FF)] = value;
    else if (c->chr_writable) c->chr[c->chr_map[addr >> 10] + (addr & 0x3FF)] = value;
}
