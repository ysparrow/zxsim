// Machine tests with small ROMs built in code; no downloads needed.
#include <cmath>
#include <cstring>
#include <memory>
#include "m6502.h"
#include "nesdebug.h"
#include "nesmachine.h"
#include "nes_rom_builder.h"
#include "../test_util.h"

using nesrom::Rom;

namespace {

struct Del { void operator()(NESMachine* m) const { nes_machine_free(m); } };
using Machine = std::unique_ptr<NESMachine, Del>;

Machine load(const std::vector<uint8_t>& image, const char* name = "t.nes", NESRegion r = NES_REGION_AUTO) {
  Machine m(nes_machine_create());
  char err[200] = "";
  const int ok = nes_machine_load_rom(m.get(), image.data(), image.size(), name, r, err, sizeof err);
  INFO(err);
  REQUIRE(ok == 1);
  return m;
}

void frames(Machine& m, int n) {
  while (n--) nes_machine_run_frame(m.get());
}

uint8_t ram(const Machine& m, uint16_t a) { return nes_machine_peek(m.get(), a); }

uint16_t pixel(const Machine& m, int x, int y) { return nes_machine_framebuffer(m.get())[y * NES_SCREEN_W + x]; }

NESCartInfo info(const std::vector<uint8_t>& d, const char* name) {
  NESCartInfo i{};
  char err[200] = "";
  const int ok = nes_rom_info(d.data(), d.size(), name, &i, err, sizeof err);
  INFO(err);
  REQUIRE(ok == 1);
  return i;
}

std::string loadError(const std::vector<uint8_t>& d) {
  Machine m(nes_machine_create());
  char err[200] = "";
  CHECK(nes_machine_load_rom(m.get(), d.data(), d.size(), "x.nes", NES_REGION_AUTO, err, sizeof err) == 0);
  NESCartInfo i;
  CHECK(nes_machine_cart_info(m.get(), &i) == 0);
  return err;
}

}  // namespace

TEST_CASE("iNES header") {
  Rom r;
  r.flags6 = 0x13;                              // mapper 1, vertical, battery
  const NESCartInfo i = info(r.image(), "/some/dir/game.nes");
  CHECK(i.mapper == 1);
  CHECK(i.submapper == 0);
  CHECK(i.prg_rom == 0x8000);
  CHECK(i.chr_rom == 0x2000);
  CHECK(i.prg_ram == 0x2000);
  CHECK(i.chr_ram == 0);
  CHECK(i.battery == 1);
  CHECK(i.nes20 == 0);
  CHECK(std::string(i.name) == "game.nes");
}

TEST_CASE("CRC32 is over PRG then CHR") {
  Rom r;
  r.prg.assign(0x4000, 0);
  r.chr.clear();
  std::vector<uint8_t> d = {'N', 'E', 'S', 0x1A, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  d.insert(d.end(), 0x4000, 0);
  const NESCartInfo i = info(d, "z.nes");
  CHECK(i.crc32 == 0xAB54D286u);                // CRC-32 of 16 KiB of zeros
  CHECK(i.chr_ram == 0x2000);
}

TEST_CASE("garbage in bytes 7-15 is ignored") {
  Rom r;
  r.flags6 = 0x10;
  r.flags7 = 'D';
  std::memcpy(r.header, "iskDude!", 8);
  const NESCartInfo i = info(r.image(), "a.nes");
  CHECK(i.mapper == 1);
  CHECK(i.nes20 == 0);
  CHECK(i.region == NES_REGION_NTSC);
}

TEST_CASE("NES 2.0 fields, exponent sizes and trainer") {
  Rom r;
  r.flags6 = 0x20;
  r.flags7 = 0x18;                              // NES 2.0, mapper bits 4-7 = 1
  r.header[0] = 0x31;                           // submapper 3, mapper bits 8-11 = 1
  r.header[2] = 0x70;                           // 8K PRG NVRAM
  r.header[3] = 0x09;                           // 32K CHR RAM
  r.header[4] = 3;                              // Dendy
  r.chr.clear();
  NESCartInfo i = info(r.image(), "a (Europe).nes");
  CHECK(i.nes20 == 1);
  CHECK(i.mapper == 0x112);
  CHECK(i.submapper == 3);
  CHECK(i.prg_ram == 0x2000);
  CHECK(i.chr_ram == 0x8000);
  CHECK(i.region == NES_REGION_DENDY);          // the header beats the name

  std::vector<uint8_t> d = {'N', 'E', 'S', 0x1A, (13 << 2) | 1, 0, 0, 0x08, 0, 0x0F, 0, 0, 0, 0, 0, 0};
  d.insert(d.end(), 3 * 8192, 0x5A);            // 2^13 * 3
  CHECK(info(d, "e.nes").prg_rom == 3 * 8192);

  Rom t;
  t.trainer.assign(512, 0);
  t.trainer[0] = 0xAB;
  t.jmpSelf();
  Machine m = load(t.image());
  CHECK(nes_machine_peek(m.get(), 0x7000) == 0xAB);
  CHECK(nes_machine_peek(m.get(), 0x8000) == 0x4C);
}

TEST_CASE("region detection order") {
  Rom r;
  const std::vector<uint8_t> d = r.image();
  auto region = [&](const char* name) { return info(d, name).region; };
  CHECK(region("Game.nes") == NES_REGION_NTSC);
  CHECK(region("Game (Europe).nes") == NES_REGION_PAL);
  CHECK(region("Game (E) [!].nes") == NES_REGION_PAL);
  CHECK(region("Game (pal).nes") == NES_REGION_PAL);
  CHECK(region("Game (USA, Europe).nes") == NES_REGION_NTSC);
  CHECK(region("Game (World).nes") == NES_REGION_NTSC);
  CHECK(region("Game (Japan, Europe).nes") == NES_REGION_NTSC);
  CHECK(region("Europe.nes") == NES_REGION_NTSC);

  Rom p;
  p.header[1] = 1;                              // iNES TV system bit
  const std::vector<uint8_t> e = p.image();
  CHECK(info(e, "Game.nes").region == NES_REGION_PAL);
  CHECK(info(e, "Game (USA).nes").region == NES_REGION_NTSC);

  Rom n;
  n.flags7 = 0x08;                              // NES 2.0 says NTSC
  CHECK(info(n.image(), "Game (Europe).nes").region == NES_REGION_NTSC);
  n.header[4] = 2;                              // multi-region: fall back to the name
  CHECK(info(n.image(), "Game (Europe).nes").region == NES_REGION_PAL);

  Machine m = load(d, "Game (Europe).nes");
  CHECK(nes_machine_region(m.get()) == NES_REGION_PAL);
  nes_machine_set_region(m.get(), NES_REGION_DENDY);
  CHECK(nes_machine_region(m.get()) == NES_REGION_DENDY);
  nes_machine_set_region(m.get(), NES_REGION_AUTO);
  CHECK(nes_machine_region(m.get()) == NES_REGION_PAL);
  CHECK(nes_machine_region(load(d, "Game (Europe).nes", NES_REGION_NTSC).get()) == NES_REGION_NTSC);
}

TEST_CASE("corrupt and hostile files") {
  Rom r;
  std::vector<uint8_t> good = r.image();
  CHECK(!loadError({}).empty());
  CHECK(!loadError(std::vector<uint8_t>(good.begin(), good.begin() + 15)).empty());
  CHECK(!loadError(std::vector<uint8_t>(good.begin(), good.end() - 1)).empty());
  std::vector<uint8_t> d = good;
  d[4] = 0;
  CHECK(!loadError(d).empty());                 // no PRG
  d = good;
  d[6] = 0x30;
  d[7] = 0x60;
  CHECK(loadError(d) == "Unsupported mapper 99");
  d = good;
  d[7] = 0x08; d[9] = 0x0F; d[4] = 0xFF;        // 2^63 * 7 bytes
  CHECK(!loadError(d).empty());
  d[9] = 0xFF; d[5] = 0xFF;
  CHECK(!loadError(d).empty());
  CHECK(!loadError({'P', 'K', 3, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}).empty());

  // Random headers over random lengths must never crash.
  uint32_t seed = 12345;
  auto rnd = [&]() { seed = seed * 1103515245u + 12345u; return (uint8_t)(seed >> 16); };
  Machine m(nes_machine_create());
  for (int n = 0; n < 3000; n++) {
    std::vector<uint8_t> f = {'N', 'E', 'S', 0x1A};
    for (int k = 0; k < 12; k++) f.push_back(rnd());
    if (n & 1) { f[4] &= 3; f[5] &= 3; f[6] &= 0x3F; f[7] &= 0x0C; f[9] &= 0x11; }
    f.resize(16 + (size_t)(rnd() % 8) * 0x2000 + (rnd() & 1) * 512, rnd());
    char err[100];
    if (nes_machine_load_rom(m.get(), f.data(), f.size(), "r.nes", NES_REGION_AUTO, err, sizeof err))
      nes_machine_run_frame(m.get());
  }

  // A failed load leaves the machine as it was.
  Rom ok;
  ok.lda_sta(0x42, 0x0010);
  ok.jmpSelf();
  Machine k = load(ok.image());
  frames(k, 1);
  char err[100];
  CHECK(nes_machine_load_rom(k.get(), d.data(), d.size(), "bad.nes", NES_REGION_AUTO, err, sizeof err) == 0);
  CHECK(ram(k, 0x10) == 0x42);
}

TEST_CASE("nametable mirroring") {
  for (int vertical = 0; vertical < 2; vertical++) {
    Rom r;
    r.flags6 = (uint8_t)vertical;
    r.waitVblank();
    r.waitVblank();
    r.lda_sta(0x20, 0x2006);
    r.lda_sta(0x00, 0x2006);
    r.lda_sta(0x11, 0x2007);                    // $2000
    r.lda_sta(0x2C, 0x2006);
    r.lda_sta(0x01, 0x2006);
    r.lda_sta(0x22, 0x2007);                    // $2C01
    r.jmpSelf();
    Machine m = load(r.image());
    frames(m, 4);
    auto p = [&](uint16_t a) { return (int)nes_debug_ppu_peek(m.get(), a); };
    CHECK(p(0x2000) == 0x11);
    CHECK(p(vertical ? 0x2800 : 0x2400) == 0x11);
    CHECK(p(vertical ? 0x2400 : 0x2800) == 0x00);
    CHECK(p(vertical ? 0x2401 : 0x2801) == 0x22);
  }
}

TEST_CASE("controllers: strobe, shifting and open bus") {
  Rom r;
  r.lda_sta(1, 0x4016);
  r.lda_sta(0, 0x4016);
  r.code({0xA2, 0x00});                          // LDX #0
  const uint16_t loop = r.here();
  r.code({0xAD, 0x16, 0x40, 0x95, 0x10});        // LDA $4016 / STA $10,X
  r.code({0xAD, 0x17, 0x40, 0x95, 0x20});        // LDA $4017 / STA $20,X
  r.code({0xE8, 0xE0, 0x0A, 0xD0});              // INX / CPX #10 / BNE
  r.code({(uint8_t)(loop - (r.here() + 1))});
  r.jmpSelf();
  Machine m = load(r.image());
  nes_machine_set_pad(m.get(), 0, NES_PAD_A | NES_PAD_START | NES_PAD_RIGHT);
  nes_machine_set_pad(m.get(), 1, NES_PAD_B);
  frames(m, 2);
  const int pad1[10] = {1, 0, 0, 1, 0, 0, 0, 1, 1, 1};     // ones after the eighth bit
  const int pad2[10] = {0, 1, 0, 0, 0, 0, 0, 0, 1, 1};
  for (int i = 0; i < 10; i++) {
    CHECK((int)ram(m, (uint16_t)(0x10 + i)) == (0x40 | pad1[i]));       // $40: the address high byte
    CHECK((int)ram(m, (uint16_t)(0x20 + i)) == (0x40 | pad2[i]));
  }
}

TEST_CASE("OAM DMA copies a page and takes 513 or 514 cycles") {
  int lengths[2] = {0, 0};
  for (int variant = 0; variant < 2; variant++) {
    Rom r;
    r.code({0xA2, 0x00});                        // fill $0300 with its index
    r.code({0x8A, 0x9D, 0x00, 0x03, 0xE8, 0xD0, 0xF9});
    if (variant) r.code({0xA5, 0x00});           // 3 cycles: changes the parity
    r.lda_sta(3, 0x4014);
    r.code({0xEA});
    r.jmpSelf();
    Machine m = load(r.image());
    M6502* c = nes_machine_cpu(m.get());
    for (int i = 0; i < 3000 && !lengths[variant]; i++) {
      const bool sta = nes_machine_peek(m.get(), c->pc) == 0x8D &&
                       nes_machine_peek(m.get(), (uint16_t)(c->pc + 1)) == 0x14;
      nes_machine_step(m.get());
      if (sta) {
        const uint64_t before = nes_machine_cycles(m.get());
        nes_machine_step(m.get());               // NOP, stalled by the DMA
        lengths[variant] = (int)(nes_machine_cycles(m.get()) - before) - 2;
      }
    }
    for (int i = 0; i < 256; i++) CHECK((int)nes_debug_oam(m.get(), (uint8_t)i) == i);
  }
  CHECK(lengths[0] + lengths[1] == 513 + 514);
  CHECK((lengths[0] == 513 || lengths[0] == 514));
}

TEST_CASE("sprite 0 hit and a mid-scanline register write") {
  Rom r;
  for (int i = 0; i < 8; i++) r.chr[16 + i] = 0xFF;         // tile 1: solid colour 1
  r.code({0x78, 0xA2, 0xFF, 0x9A});
  r.waitVblank();
  r.waitVblank();
  r.lda_sta(0x3F, 0x2006);
  r.lda_sta(0x01, 0x2006);
  r.lda_sta(0x16, 0x2007);                       // background colour 1
  r.lda_sta(0x20, 0x2006);
  r.lda_sta(0x00, 0x2006);
  r.code({0xA9, 0x01, 0xA2, 0x04, 0xA0, 0x00});  // fill the nametable with tile 1
  r.code({0x8D, 0x07, 0x20, 0x88, 0xD0, 0xFA, 0xCA, 0xD0, 0xF7});
  r.lda_sta(0x23, 0x2006);                       // attributes back to palette 0
  r.lda_sta(0xC0, 0x2006);
  r.code({0xA9, 0x00, 0xA2, 0x40, 0x8D, 0x07, 0x20, 0xCA, 0xD0, 0xFA});
  r.lda_sta(0, 0x2003);
  r.lda_sta(50, 0x2004);                         // y
  r.lda_sta(1, 0x2004);                          // tile
  r.lda_sta(0, 0x2004);                          // attributes
  r.lda_sta(100, 0x2004);                        // x
  r.lda_sta(0, 0x2005);
  r.lda_sta(0, 0x2005);
  r.lda_sta(0, 0x2000);
  r.waitVblank();
  r.lda_sta(0x1E, 0x2001);
  const uint16_t top = r.here();
  r.code({0x2C, 0x02, 0x20, 0x70, 0xFB});        // wait for the flag to clear
  r.code({0x2C, 0x02, 0x20, 0x50, 0xFB});        // wait for the hit
  r.lda_sta(0x1F, 0x2001);                       // greyscale from here on
  r.waitVblank();
  r.lda_sta(0x1E, 0x2001);
  r.code({0x4C, top & 0xFF, top >> 8});
  Machine m = load(r.image());
  frames(m, 8);
  CHECK(pixel(m, 0, 10) == 0x16);
  CHECK(pixel(m, 255, 50) == 0x16);
  CHECK(pixel(m, 0, 51) == 0x16);
  CHECK(pixel(m, 255, 51) == 0x10);              // the write landed on the hit line
  CHECK(pixel(m, 0, 52) == 0x10);
  int change = -1;
  for (int x = 0; x < 256 && change < 0; x++)
    if (pixel(m, x, 51) == 0x10) change = x;
  CHECK(change > 100);                           // after the sprite at x=100
  CHECK(change < 140);
}

TEST_CASE("frames: cycle counts, end position, phase") {
  Rom r;
  r.jmpSelf();
  const double cycles[3] = {341 * 262 / 3.0, 341 * 312 / 3.2, 341 * 312 / 3.0};
  const NESRegion regions[3] = {NES_REGION_NTSC, NES_REGION_PAL, NES_REGION_DENDY};
  for (int k = 0; k < 3; k++) {
    Machine m = load(r.image(), "t.nes", regions[k]);
    frames(m, 2);
    const uint64_t c0 = nes_machine_cycles(m.get());
    NESFrameInfo a, b;
    nes_machine_frame_info(m.get(), &a);
    frames(m, 1);
    nes_machine_frame_info(m.get(), &b);
    frames(m, 29);
    CHECK(std::fabs((double)(nes_machine_cycles(m.get()) - c0) / 30 - cycles[k]) < 1.0);
    int line, dot;
    nes_machine_beam(m.get(), &line, &dot);
    CHECK(line == 240);
    CHECK(nes_machine_frame_count(m.get()) == 32);
    CHECK(a.region == regions[k]);
    CHECK(a.samples_per_dot == (k == 0 ? 8 : 10));
    CHECK(a.phase_per_line == (k == 0 ? 4 : 2));
    CHECK(a.first_line_odd == 0);
    CHECK(a.pixel_aspect == doctest::Approx(k == 0 ? 8.0 / 7.0 : 1.3862));
    // With rendering off a frame is lines * 341 dots.
    const int step = (341 * (k == 0 ? 262 : 312) * a.samples_per_dot) % 12;
    CHECK(b.phase == (a.phase + step) % 12);
  }
}

TEST_CASE("NTSC skips a dot on odd frames while rendering") {
  Rom r;
  r.waitVblank();
  r.waitVblank();
  r.lda_sta(0x08, 0x2001);
  r.jmpSelf();
  Machine m = load(r.image());
  frames(m, 6);
  int seen[12] = {0};
  NESFrameInfo prev;
  nes_machine_frame_info(m.get(), &prev);
  for (int i = 0; i < 6; i++) {
    frames(m, 1);
    NESFrameInfo now;
    nes_machine_frame_info(m.get(), &now);
    seen[(now.phase - prev.phase + 12) % 12]++;
    prev = now;
  }
  CHECK(seen[4] == 3);                           // full frames
  CHECK(seen[8] == 3);                           // 8 samples short
}

TEST_CASE("PAL blanks the border") {
  Rom r;
  r.waitVblank();
  r.waitVblank();
  r.lda_sta(0x3F, 0x2006);
  r.lda_sta(0x00, 0x2006);
  r.lda_sta(0x21, 0x2007);
  r.lda_sta(0x00, 0x2006);
  r.lda_sta(0x00, 0x2006);
  r.jmpSelf();
  Machine m = load(r.image(), "t.nes", NES_REGION_PAL);
  frames(m, 5);
  CHECK(pixel(m, 100, 0) == 0x0F);
  CHECK(pixel(m, 1, 100) == 0x0F);
  CHECK(pixel(m, 254, 100) == 0x0F);
  CHECK(pixel(m, 2, 1) == 0x21);
  CHECK(pixel(m, 253, 239) == 0x21);
  Machine n = load(r.image());
  frames(n, 5);
  CHECK(pixel(n, 0, 0) == 0x21);
}

TEST_CASE("reset keeps RAM, power clears it; battery RAM survives both") {
  Rom r;
  r.flags6 = 0x02;
  r.code({0xE6, 0x10, 0xE6, 0x10});              // INC $10 twice
  r.lda_sta(0x99, 0x6000);
  r.jmpSelf();
  Machine m = load(r.image());
  frames(m, 1);
  CHECK(ram(m, 0x10) == 2);
  CHECK(nes_machine_battery_size(m.get()) == 0x2000);
  CHECK(nes_machine_battery_dirty(m.get(), 0) == 1);
  CHECK(nes_machine_battery_dirty(m.get(), 1) == 1);
  CHECK(nes_machine_battery_dirty(m.get(), 0) == 0);
  nes_machine_reset(m.get());
  frames(m, 1);
  CHECK(ram(m, 0x10) == 4);
  nes_machine_power(m.get());
  CHECK(ram(m, 0x10) == 0);
  CHECK(ram(m, 0x6000) == 0x99);
  std::vector<uint8_t> sav(0x2000, 0x33);
  CHECK(nes_machine_battery_write(m.get(), sav.data(), 100) == 0);
  CHECK(nes_machine_battery_write(m.get(), sav.data(), sav.size()) == 1);
  CHECK(ram(m, 0x7FFF) == 0x33);
  std::vector<uint8_t> back(0x2000);
  CHECK(nes_machine_battery_read(m.get(), back.data(), back.size()) == 0x2000);
  CHECK(back == sav);
  nes_machine_poke(m.get(), 0x0123, 7);
  CHECK(ram(m, 0x0923) == 7);                    // mirrored
}

TEST_CASE("MMC1 ignores the second of two consecutive writes") {
  Rom r;
  r.flags6 = 0x10;
  r.prg.assign(0x10000, 0xEA);
  for (int b = 0; b < 4; b++) r.prg[(size_t)b * 0x4000 + 0x100] = (uint8_t)(0xB0 + b);
  r.at = 0xC000;                                 // the fixed last bank
  r.code({0xA9, 0x80, 0x8D, 0x00, 0x80});
  r.lda_sta(1, 0xE000);
  r.lda_sta(0, 0xE000);
  r.lda_sta(0, 0xE000);
  r.lda_sta(0, 0xE000);
  r.code({0xEE, 0x00, 0xE0});                    // INC $E000: writes 0, then 1
  r.jmpSelf();
  r.prg[0xE000 - 0x8000 + 0x8000] = 0x00;        // file offset of CPU $E000
  r.vector(1, 0xC000);
  std::vector<uint8_t> d = r.image();
  d[16 + 0xFFFC] = 0x00;
  d[16 + 0xFFFD] = 0xC0;
  Machine m = load(d);
  frames(m, 1);
  CHECK((int)ram(m, 0x8100) == 0xB1);
  CHECK((int)ram(m, 0xC100) == 0xB3);
}

TEST_CASE("a jammed CPU and an empty machine still make frames and audio") {
  Rom r;
  r.code({0x02});                                // KIL
  Machine m = load(r.image());
  frames(m, 3);
  CHECK(nes_machine_frame_count(m.get()) == 3);

  Machine e(nes_machine_create());
  frames(e, 2);
  CHECK(nes_machine_frame_count(e.get()) == 2);
  CHECK(pixel(e, 100, 100) == 0x0F);
  float buf[4096];
  nes_machine_set_audio_rate(e.get(), 48000);
  for (int k = 0; k < 2; k++) {
    Machine& t = k ? m : e;
    nes_machine_set_audio_rate(t.get(), 48000);
    size_t total = 0, n;
    for (int f = 0; f < 60; f++) {
      nes_machine_run_frame(t.get());
      while ((n = nes_machine_audio_read(t.get(), buf, 4096)) > 0) {
        total += n;
        for (size_t i = 0; i < n; i++) REQUIRE(buf[i] == 0.0f);
      }
    }
    CHECK(std::fabs((double)total - 60 * 48000 * nes_region_frame_seconds(NES_REGION_NTSC)) < 20);
  }
}

TEST_CASE("save states are not implemented yet") {
  Rom r;
  r.jmpSelf();
  Machine m = load(r.image());
  char err[100] = "";
  CHECK(nes_machine_save_state(m.get(), nullptr, nullptr, 0) == 0);
  CHECK(nes_machine_load_state(m.get(), nullptr, 0, err, sizeof err) == 0);
  CHECK(std::string(err).find("not implemented") != std::string::npos);
}

TEST_CASE("signal levels and palette") {
  NESSignalLevels lv;
  nes_signal_levels(&lv);
  CHECK(lv.low[1] == doctest::Approx(0.0));
  CHECK(lv.high[2] == doctest::Approx(1.0));
  CHECK(lv.attenuation == doctest::Approx(0.746));
  CHECK(nes_signal_sample(0x20, 3, NES_REGION_NTSC) == doctest::Approx(1.0));
  CHECK(nes_signal_sample(0x1D, 3, NES_REGION_NTSC) == doctest::Approx(0.0));
  CHECK(nes_signal_sample(0x2E, 3, NES_REGION_NTSC) == doctest::Approx(0.0));
  CHECK(nes_signal_sample(0x16, -12, NES_REGION_NTSC) == nes_signal_sample(0x16, 0, NES_REGION_NTSC));
  for (int p = 0; p < 12; p++) {                 // PAL swaps red and green emphasis
    CHECK(nes_signal_sample(0x20 | 0x40, p, NES_REGION_PAL) == nes_signal_sample(0x20 | 0x80, p, NES_REGION_NTSC));
    CHECK(nes_signal_sample(0x20 | 0x80, p, NES_REGION_DENDY) == nes_signal_sample(0x20 | 0x40, p, NES_REGION_NTSC));
  }
  std::vector<float> pal(NES_PALETTE_SIZE * 3);
  nes_palette_rgb(NES_REGION_NTSC, pal.data());
  auto c = [&](int i, int k) { return pal[(size_t)i * 3 + (size_t)k]; };
  CHECK(c(0x16, 0) > 0.6f); CHECK(c(0x16, 1) < 0.3f); CHECK(c(0x16, 2) < 0.2f);       // red
  CHECK(c(0x1A, 1) > 0.45f); CHECK(c(0x1A, 0) < 0.25f); CHECK(c(0x1A, 2) < 0.25f);    // green
  CHECK(c(0x12, 2) > 0.8f); CHECK(c(0x12, 0) < 0.4f); CHECK(c(0x12, 1) < 0.35f);      // blue
  CHECK(c(0x21, 2) > 0.9f); CHECK(c(0x21, 0) > 0.2f); CHECK(c(0x21, 0) < 0.55f); CHECK(c(0x21, 1) > 0.45f);
  CHECK(c(0x27, 0) > 0.85f); CHECK(c(0x27, 1) > 0.45f); CHECK(c(0x27, 1) < 0.75f); CHECK(c(0x27, 2) < 0.2f);
  for (int k = 0; k < 3; k++) {
    CHECK(c(0x0F, k) == doctest::Approx(0.0));
    CHECK(c(0x20, k) == doctest::Approx(1.0));
    CHECK(c(0x00, k) == doctest::Approx(c(0x00, 0)));      // grey column
  }
  CHECK(c(0x20 | 0x40, 1) < c(0x20, 1));         // red emphasis dims green
}
