// Cartridge mapper tests on ROMs built in code. Most drive the cartridge
// directly (the private interface); timing tests run the whole machine.
#include <cstring>
#include <memory>
#include <string>
#include <vector>
#include "../test_util.h"
extern "C" {
#include "nes_internal.h"
}

namespace {

// NES 2.0 image. Every 8K PRG page holds its number at offsets 0 and $1000,
// every 1K CHR page its number at offset 0.
struct Spec {
  int mapper, sub = 0;
  int prg8k = 16, chr1k = 128;          // chr1k 0 = 8K of CHR RAM
  uint32_t ram = 8192;                  // volatile PRG RAM
  uint8_t flags6 = 0;
};

uint8_t shiftCount(uint32_t bytes) {
  uint8_t n = 0;
  while (bytes && (64u << n) < bytes) n++;
  return bytes ? n : 0;
}

std::vector<uint8_t> image(const Spec& s) {
  std::vector<uint8_t> d = {'N', 'E', 'S', 0x1A, (uint8_t)(s.prg8k / 2), (uint8_t)(s.chr1k / 8),
                            (uint8_t)((s.mapper << 4) | s.flags6), (uint8_t)((s.mapper & 0xF0) | 8),
                            (uint8_t)((s.sub << 4) | (s.mapper >> 8)), 0, shiftCount(s.ram),
                            (uint8_t)(s.chr1k ? 0 : 7), 0, 0, 0, 0};
  std::vector<uint8_t> prg((size_t)s.prg8k * 0x2000, 0xFF), chr((size_t)s.chr1k * 0x400, 0);
  for (int i = 0; i < s.prg8k; i++) prg[(size_t)i * 0x2000] = prg[(size_t)i * 0x2000 + 0x1000] = (uint8_t)i;
  for (int i = 0; i < s.chr1k; i++) chr[(size_t)i * 0x400] = (uint8_t)i;
  d.insert(d.end(), prg.begin(), prg.end());
  d.insert(d.end(), chr.begin(), chr.end());
  return d;
}

struct Cart {
  NESCart c{};
  uint64_t cycle = 10;
  explicit Cart(const Spec& s) {
    const std::vector<uint8_t> d = image(s);
    char err[200] = "";
    const int ok = nes_cart_load(&c, d.data(), d.size(), "t.nes", 0, err, sizeof err);
    INFO(err);
    REQUIRE(ok == 1);
    nes_cart_power(&c);
  }
  ~Cart() { nes_cart_free(&c); }
  Cart(const Cart&) = delete;
  void w(uint16_t a, uint8_t v) { c.ops->cpu_write(&c, a, v, cycle += 2); }
  uint8_t r(uint16_t a) { return c.ops->cpu_read(&c, a, 0xEE); }
  int page(int slot) { return r((uint16_t)(0x8000 + slot * 0x2000)); }             // 8K PRG page
  std::vector<int> prg() { return {page(0), page(1), page(2), page(3)}; }
  uint8_t pr(uint16_t a, unsigned flags = NES_PPU_BG) { return c.ops->ppu_read(&c, a, flags); }
  void pw(uint16_t a, uint8_t v) { c.ops->ppu_write(&c, a, v, NES_PPU_CPU); }
  std::vector<int> chr() {
    std::vector<int> v;
    for (int i = 0; i < 8; i++) v.push_back(pr((uint16_t)(i * 0x400), NES_PPU_CPU));
    return v;
  }
  // Which of the console's 1K nametables each of the four addresses reaches.
  std::string mirroring() {
    for (int i = 0; i < 4; i++) c.vram[i * 0x400] = (uint8_t)('A' + i);
    std::string s;
    for (int i = 0; i < 4; i++) s += (char)pr((uint16_t)(0x2000 + i * 0x400), NES_PPU_CPU);
    return s;
  }
  void mmc1(uint16_t a, int v) {
    for (int i = 0; i < 5; i++) w(a, (uint8_t)((v >> i) & 1));
  }
  void clocks(int n) {
    while (n--) c.ops->cpu_clock(&c);
  }
  // One filtered rise of PPU A12.
  void a12(int lowCycles = 4) {
    c.ops->ppu_addr(&c, 0x0000, 0);
    clocks(lowCycles);
    c.ops->ppu_addr(&c, 0x1000, 0);
  }
};

using V = std::vector<int>;

// ---- whole machine ----------------------------------------------------------
struct Program {
  std::vector<uint8_t> code;
  void b(std::initializer_list<int> bytes) {
    for (int x : bytes) code.push_back((uint8_t)x);
  }
  void set(uint16_t a, uint8_t v) { b({0xA9, v, 0x8D, a & 0xFF, a >> 8}); }
  void vblank() { b({0x2C, 0x02, 0x20, 0x10, 0xFB}); }
  void ppuAddr(uint16_t a) {
    set(0x2006, (uint8_t)(a >> 8));
    set(0x2006, (uint8_t)a);
  }
  // count bytes (up to 256) of v at $2007
  void ppuFill(uint16_t a, uint8_t v, int count) {
    ppuAddr(a);
    b({0xA9, v, 0xA2, count & 0xFF, 0x8D, 0x07, 0x20, 0xCA, 0xD0, 0xFA});
  }
  void cpuFill(uint16_t a, uint8_t v, int count) {
    b({0xA9, v, 0xA2, count & 0xFF, 0x9D, (a - 1) & 0xFF, (a - 1) >> 8, 0xCA, 0xD0, 0xFA});
  }
  void stop() {
    const uint16_t here = (uint16_t)(0xE000 + code.size());
    b({0x4C, here & 0xFF, here >> 8});
  }
};

struct Del { void operator()(NESMachine* m) const { nes_machine_free(m); } };
using Machine = std::unique_ptr<NESMachine, Del>;

// The program runs from the last 8K page at $E000.
Machine boot(const Spec& s, const Program& p, const std::vector<uint8_t>& chr = {}) {
  std::vector<uint8_t> d = image(s);
  const size_t last = 16 + (size_t)(s.prg8k - 1) * 0x2000;
  std::memset(&d[last], 0xFF, 0x2000);
  std::memcpy(&d[last], p.code.data(), p.code.size());
  d[last + 0x1FFC] = 0x00;
  d[last + 0x1FFD] = 0xE0;
  if (!chr.empty()) std::memcpy(&d[16 + (size_t)s.prg8k * 0x2000], chr.data(), chr.size());
  Machine m(nes_machine_create());
  char err[200] = "";
  const int ok = nes_machine_load_rom(m.get(), d.data(), d.size(), "t.nes", NES_REGION_AUTO, err, sizeof err);
  INFO(err);
  REQUIRE(ok == 1);
  return m;
}

// Steps until the mapper raises its IRQ; returns the beam position then.
std::pair<int, int> untilIrq(Machine& m, int maxSteps = 200000) {
  while (maxSteps-- && !m->cart.irq) nes_machine_step(m.get());
  REQUIRE(m->cart.irq == 1);
  int line, dot;
  nes_machine_beam(m.get(), &line, &dot);
  return {line, dot};
}

uint16_t pixel(const Machine& m, int x, int y) {
  return nes_machine_framebuffer(m.get())[y * NES_SCREEN_W + x] & 0x3F;
}

const int kMappers[] = {0, 1, 2, 3, 4, 5, 7, 9, 10, 11, 66, 69, 71, 206};

}  // namespace

TEST_CASE("bus conflicts follow the NES 2.0 submapper") {
  for (int mapper : {2, 3, 7}) {
    CAPTURE(mapper);
    for (int sub : {0, 1, 2}) {
      Spec s{mapper, sub, 16, mapper == 3 ? 128 : 0};
      Cart c(s);
      c.w(0x8000, 3);                             // the ROM holds 0 here
      if (mapper == 2) CHECK(c.page(0) == (sub == 2 ? 0 : 6));
      if (mapper == 3) CHECK(c.chr()[0] == (sub == 2 ? 0 : 24));
      if (mapper == 7) CHECK(c.page(0) == (sub == 2 ? 0 : 12));
    }
  }
}

TEST_CASE("UxROM, CNROM, AxROM, Color Dreams, GxROM banks") {
  Cart u({2, 0, 16, 0});
  u.w(0x8001, 5);
  CHECK(u.prg() == V{10, 11, 14, 15});
  Cart n({3, 0, 4, 32});
  n.w(0x8001, 2);
  CHECK(n.chr() == V{16, 17, 18, 19, 20, 21, 22, 23});
  Cart a({7, 0, 16, 0});
  a.w(0x8001, 0x02);
  CHECK(a.prg() == V{8, 9, 10, 11});
  CHECK(a.mirroring() == "AAAA");
  a.w(0x8001, 0x11);
  CHECK(a.prg() == V{4, 5, 6, 7});
  CHECK(a.mirroring() == "BBBB");
  Cart d({11, 0, 16, 128});
  d.w(0x8001, 0x21);
  CHECK(d.prg() == V{4, 5, 6, 7});
  CHECK(d.chr()[0] == 16);
  Cart g({66, 0, 16, 32});
  g.w(0x8001, 0x32);
  CHECK(g.prg() == V{12, 13, 14, 15});
  CHECK(g.chr()[0] == 16);
}

TEST_CASE("Camerica: banks, and Fire Hawk's one-screen select") {
  Cart c({71, 0, 16, 0, 8192, 1});
  c.w(0xC000, 3);
  CHECK(c.prg() == V{6, 7, 14, 15});
  CHECK(c.mirroring() == "ABAB");
  c.w(0x8000, 0x10);                              // without a submapper only $9xxx
  CHECK(c.mirroring() == "ABAB");
  c.w(0x9000, 0x10);
  CHECK(c.mirroring() == "BBBB");
  c.w(0x9000, 0x00);
  CHECK(c.mirroring() == "AAAA");
  Cart f({71, 1, 16, 0});
  f.w(0x8000, 0x10);
  CHECK(f.mirroring() == "BBBB");
}

TEST_CASE("MMC1: shift register and PRG/CHR modes") {
  Cart c({1, 0, 32, 128});
  CHECK(c.prg() == V{0, 1, 30, 31});
  c.mmc1(0xE000, 3);
  CHECK(c.prg() == V{6, 7, 30, 31});
  c.mmc1(0x8000, 0x08 | 2);                       // fix first, vertical
  CHECK(c.prg() == V{0, 1, 6, 7});
  CHECK(c.mirroring() == "ABAB");
  c.mmc1(0x8000, 0x00 | 3);                       // 32K, horizontal
  CHECK(c.prg() == V{4, 5, 6, 7});
  CHECK(c.mirroring() == "AABB");
  c.mmc1(0xA000, 5);                              // 8K CHR ignores bit 0
  CHECK(c.chr()[0] == 16);
  c.mmc1(0x8000, 0x10);
  c.mmc1(0xA000, 5);
  c.mmc1(0xC000, 9);
  CHECK(c.chr() == V{20, 21, 22, 23, 36, 37, 38, 39});

  // Of writes on consecutive cycles only the first counts.
  c.w(0x8000, 0x80);
  c.c.ops->cpu_write(&c.c, 0xE000, 1, 1000);
  c.c.ops->cpu_write(&c.c, 0xE000, 0, 1001);
  for (int i = 1; i < 5; i++) c.w(0xE000, 0);
  CHECK(c.page(0) == 2);
}

TEST_CASE("MMC1 boards: SNROM, SOROM, SXROM, SUROM, SEROM") {
  Cart sn({1, 0, 16, 0});
  sn.w(0x6000, 0x55);
  CHECK(sn.r(0x6000) == 0x55);
  sn.mmc1(0xA000, 0x10);
  CHECK(sn.r(0x6000) == 0xEE);
  sn.mmc1(0xA000, 0);
  sn.mmc1(0xE000, 0x10);
  CHECK(sn.r(0x6000) == 0xEE);

  for (uint32_t ram : {16384u, 32768u}) {
    Cart c({1, 0, 16, 0, ram});
    const int banks = (int)(ram / 8192), step = ram == 16384 ? 8 : 4;
    for (int i = 0; i < banks; i++) {
      c.mmc1(0xA000, i * step);
      c.w(0x6000, (uint8_t)(i + 1));
    }
    for (int i = 0; i < banks; i++) {
      c.mmc1(0xA000, i * step);
      CHECK(c.r(0x6000) == i + 1);
    }
  }

  Cart su({1, 0, 64, 0});
  CHECK(su.prg() == V{0, 1, 30, 31});
  su.mmc1(0xA000, 0x10);
  CHECK(su.prg() == V{32, 33, 62, 63});

  Cart se({1, 5, 4, 32});
  se.mmc1(0xE000, 1);
  CHECK(se.prg() == V{0, 1, 2, 3});
}

TEST_CASE("MMC3: banks, mirroring, RAM protection") {
  Cart c({4, 0, 32, 256});
  c.w(0x8000, 6); c.w(0x8001, 5);
  c.w(0x8000, 7); c.w(0x8001, 9);
  CHECK(c.prg() == V{5, 9, 30, 31});
  c.w(0x8000, 0x46);
  CHECK(c.prg() == V{30, 9, 5, 31});
  for (int i = 0; i < 6; i++) { c.w(0x8000, (uint8_t)i); c.w(0x8001, (uint8_t)(20 + i * 2 + 1)); }
  c.w(0x8000, 0);
  CHECK(c.chr() == V{20, 21, 22, 23, 25, 27, 29, 31});
  c.w(0x8000, 0x80);
  CHECK(c.chr() == V{25, 27, 29, 31, 20, 21, 22, 23});
  c.w(0xA000, 0);
  CHECK(c.mirroring() == "ABAB");
  c.w(0xA000, 1);
  CHECK(c.mirroring() == "AABB");

  c.w(0x6000, 1);
  c.w(0xA001, 0xC0);
  c.w(0x6000, 2);
  CHECK(c.r(0x6000) == 1);
  c.w(0xA001, 0x00);
  CHECK(c.r(0x6000) == 0xEE);

  Cart four({4, 0, 16, 128, 8192, 8});
  four.w(0xA000, 1);
  CHECK(four.mirroring() == "ABCD");
}

TEST_CASE("MMC6: two 512 byte halves with their own enables") {
  Cart c({4, 1, 16, 128, 1024});
  CHECK(c.r(0x7000) == 0xEE);
  c.w(0x8000, 0x20);
  c.w(0xA001, 0x30);                              // low half only
  c.w(0x7001, 7);
  c.w(0x7201, 8);
  CHECK(c.r(0x7401) == 7);                        // mirrored
  CHECK(c.r(0x7201) == 0);
  CHECK(c.r(0x6000) == 0xEE);
  c.w(0xA001, 0xF0);
  c.w(0x7201, 8);
  CHECK(c.r(0x7201) == 8);
}

TEST_CASE("MMC3: counter, A12 filter and the two revisions") {
  for (int sub : {0, 4}) {
    CAPTURE(sub);
    Cart c({4, sub});
    c.w(0xC000, 2); c.w(0xC001, 0); c.w(0xE001, 0);
    c.a12(); c.a12();
    CHECK(c.c.irq == 0);
    c.a12(2);                                     // too short a low: not counted
    CHECK(c.c.irq == 0);
    c.a12();
    CHECK(c.c.irq == 1);
    c.w(0xE000, 0);
    CHECK(c.c.irq == 0);
    c.w(0xC000, 0); c.w(0xC001, 0); c.w(0xE001, 0);
    c.a12();                                      // forced reload to 0: both raise it
    CHECK(c.c.irq == 1);
    c.w(0xE000, 0); c.w(0xE001, 0);
    c.a12();                                      // staying at 0: revision B only
    CHECK(c.c.irq == (sub == 4 ? 0 : 1));
  }
}

TEST_CASE("MMC3 IRQ lands on the scanline it counts") {
  struct { uint8_t ctrl; int dot; int offset; } const modes[] = {{0x08, 260, -1}, {0x10, 324, -2}, {0x20, 260, -1}};
  for (const auto& mode : modes) {
    CAPTURE((int)mode.ctrl);
    Program p;
    p.vblank(); p.vblank();
    // All sprites off screen: with 8x16 the empty slots then use $1000.
    p.set(0x2003, 0);
    p.b({0xA9, 0xFF, 0xA2, 0x00, 0x8D, 0x04, 0x20, 0xCA, 0xD0, 0xFA});
    p.set(0x2000, mode.ctrl);
    p.set(0x2001, 0x18);
    p.vblank();
    p.set(0xC000, 40); p.set(0xC001, 0); p.set(0xE001, 0);
    p.stop();
    Machine m = boot({4}, p);
    const auto at = untilIrq(m);
    CHECK(at.first == 40 + mode.offset);
    CHECK(at.second >= mode.dot);
    CHECK(at.second < mode.dot + 24);
  }
}

TEST_CASE("Namco 108 (206)") {
  Cart c({206, 0, 16, 64});
  c.w(0x8000, 0xC6); c.w(0x8001, 5);              // mode bits are ignored
  c.w(0x8000, 7); c.w(0x8001, 6);
  CHECK(c.prg() == V{5, 6, 14, 15});
  for (int i = 0; i < 6; i++) { c.w(0x8000, (uint8_t)i); c.w(0x8001, (uint8_t)(10 + i * 2)); }
  CHECK(c.chr() == V{10, 11, 12, 13, 14, 16, 18, 20});
  c.w(0xA000, 1);
  CHECK(c.mirroring() == "AABB");                 // header only
  Cart fixed({206, 1, 4, 64});
  fixed.w(0x8000, 6); fixed.w(0x8001, 2);
  CHECK(fixed.prg() == V{0, 1, 2, 3});
}

TEST_CASE("MMC2 and MMC4: the latch affects the next fetch") {
  for (int mapper : {9, 10}) {
    CAPTURE(mapper);
    Cart c({mapper, 0, 16, 128});
    c.w(0xA000, 2);
    if (mapper == 9) CHECK(c.prg() == V{2, 13, 14, 15});
    else CHECK(c.prg() == V{4, 5, 14, 15});
    c.w(0xB000, 1); c.w(0xC000, 2); c.w(0xD000, 3); c.w(0xE000, 4);
    CHECK(c.pr(0x0000) == 8);                     // latches start at $FE
    CHECK(c.pr(0x1000) == 16);
    c.c.chr[2 * 0x1000 + 0xFD8] = 0x77;
    CHECK(c.pr(0x0FD8) == 0x77);                  // still the old bank
    CHECK(c.pr(0x0000) == 4);
    c.pr(0x0FE9);                                 // MMC2 decodes one address on the left
    CHECK(c.pr(0x0000) == (mapper == 9 ? 4 : 8));
    c.pr(0x0FE8);
    CHECK(c.pr(0x0000) == 8);
    c.pr(0x1FDF);
    CHECK(c.pr(0x1000) == 12);
    c.pr(0x1FE8);
    CHECK(c.pr(0x1000) == 16);
    c.w(0xF000, 1);
    CHECK(c.mirroring() == "AABB");
  }
}

TEST_CASE("FME-7: banks, ROM or RAM at $6000") {
  Cart c({69, 0, 16, 128});
  auto reg = [&](int r, int v) { c.w(0x8000, (uint8_t)r); c.w(0xA000, (uint8_t)v); };
  for (int i = 0; i < 8; i++) reg(i, 40 + i);
  CHECK(c.chr() == V{40, 41, 42, 43, 44, 45, 46, 47});
  reg(9, 3); reg(10, 4); reg(11, 5);
  CHECK(c.prg() == V{3, 4, 5, 15});
  reg(8, 7);
  CHECK(c.r(0x6000) == 7);                        // ROM
  reg(8, 0x40);
  CHECK(c.r(0x6000) == 0xEE);                     // RAM, not enabled
  reg(8, 0xC0);
  c.w(0x6000, 0x5A);
  CHECK(c.r(0x6000) == 0x5A);
  reg(12, 2);
  CHECK(c.mirroring() == "AAAA");

  reg(14, 100); reg(15, 0); reg(13, 0x81);
  c.clocks(100);
  CHECK(c.c.irq == 0);
  c.clocks(1);                                    // $0000 -> $FFFF
  CHECK(c.c.irq == 1);
  reg(13, 0x00);
  CHECK(c.c.irq == 0);
}

TEST_CASE("MMC5: PRG modes, RAM protection, multiplier") {
  Cart c({5, 0, 32, 128, 65536});
  CHECK(c.page(3) == 31);
  c.w(0x5100, 0); c.w(0x5117, 0x86);
  CHECK(c.prg() == V{4, 5, 6, 7});
  c.w(0x5100, 1); c.w(0x5115, 0x8A); c.w(0x5117, 0x8E);
  CHECK(c.prg() == V{10, 11, 14, 15});
  c.w(0x5100, 2); c.w(0x5116, 0x93);
  CHECK(c.prg() == V{10, 11, 19, 14});
  c.w(0x5100, 3); c.w(0x5114, 0x81); c.w(0x5115, 0x82);
  CHECK(c.prg() == V{1, 2, 19, 14});

  c.w(0x5114, 2);                                 // RAM page 2 at $8000
  c.w(0x8000, 0x11);
  CHECK(c.r(0x8000) == 0);                        // protected
  c.w(0x5102, 2); c.w(0x5103, 1);
  c.w(0x8000, 0x11);
  c.w(0x5113, 2);
  CHECK(c.r(0x6000) == 0x11);
  c.w(0x5113, 7);
  c.w(0x6000, 0x22);
  CHECK(c.r(0x6000) == 0x22);
  c.w(0x5103, 0);
  c.w(0x6000, 0x33);
  CHECK(c.r(0x6000) == 0x22);

  c.w(0x5205, 200); c.w(0x5206, 100);
  CHECK(c.r(0x5205) == (20000 & 0xFF));
  CHECK(c.r(0x5206) == (20000 >> 8));
  for (uint16_t a = 0x5000; a <= 0x5015; a++) c.w(a, 0xFF);
}

TEST_CASE("MMC5: nametables, ExRAM, fill mode, CHR sets") {
  Cart c({5, 0, 4, 1024 / 8 * 8});
  c.w(0x5105, 0x44);
  CHECK(c.mirroring() == "ABAB");
  c.w(0x5104, 2);
  c.w(0x5C00, 0x42);
  CHECK(c.r(0x5C00) == 0x42);
  c.w(0x5104, 0);
  CHECK(c.r(0x5C00) == 0xEE);                     // not readable in modes 0 and 1
  c.w(0x5105, 0xE4);                              // CIRAM 0, CIRAM 1, ExRAM, fill
  c.w(0x5106, 0x21); c.w(0x5107, 2);
  c.c.vram[0] = 1; c.c.vram[0x400] = 2;
  auto peek = [&](uint16_t a) { return (int)c.c.ops->ppu_peek(&c.c, a); };
  CHECK(peek(0x2000) == 1);
  CHECK(peek(0x2400) == 2);
  CHECK(peek(0x2800) == 0x42);
  CHECK(peek(0x2C00) == 0x21);
  CHECK(peek(0x2FC0) == 0xAA);
  c.w(0x5C00, 9);                                 // outside the frame: stores 0
  CHECK(peek(0x2800) == 0);

  // 1K mode: 8x8 sprites use the A registers for everything.
  c.w(0x5101, 3);
  for (int i = 0; i < 12; i++) c.w((uint16_t)(0x5120 + i), (uint8_t)(50 + i));
  CHECK(c.pr(0x0400, NES_PPU_BG) == 51);
  CHECK(c.pr(0x0400, NES_PPU_BG | NES_PPU_TALL) == 59);
  CHECK(c.pr(0x1400, NES_PPU_BG | NES_PPU_TALL) == 59);
  CHECK(c.pr(0x1400, NES_PPU_SPRITE | NES_PPU_TALL) == 55);
  CHECK(c.pr(0x1400, NES_PPU_CPU | NES_PPU_TALL) == 59);     // B written last
  c.w(0x5120, 50);
  CHECK(c.pr(0x1400, NES_PPU_CPU | NES_PPU_TALL) == 55);
  c.w(0x5101, 0); c.w(0x5127, 2);
  CHECK(c.pr(0x0400, NES_PPU_SPRITE) == 17);
  c.w(0x5130, 1); c.w(0x5101, 3); c.w(0x5120, 3);
  CHECK(c.pr(0x0000, NES_PPU_SPRITE) == 3);       // bank 259 of 128 wraps
}

TEST_CASE("MMC5 scanline IRQ and in-frame flag") {
  for (int target : {1, 100, 239}) {
    CAPTURE(target);
    Program p;
    p.vblank(); p.vblank();
    p.set(0x2001, 0x18);
    p.vblank();
    p.set(0x5203, (uint8_t)target); p.set(0x5204, 0x80);
    p.stop();
    Machine m = boot({5}, p);
    const auto at = untilIrq(m);
    CHECK(at.first == target);
    CHECK(at.second < 30);
    CHECK((nes_machine_peek(m.get(), 0x5204) & 0xC0) == 0xC0);
    // Through vblank the chip sees no reads.
    int line = 0, dot;
    for (int i = 0; i < 100000 && line != 245; i++) {
      nes_machine_step(m.get());
      nes_machine_beam(m.get(), &line, &dot);
    }
    CHECK((nes_machine_peek(m.get(), 0x5204) & 0x40) == 0);
  }
}

// CHR: 4K page 0 blank; in page 1 tile 1 is colour 1 and tile 2 colour 2; page 2
// tile 0 is colour 3.
std::vector<uint8_t> solidTiles() {
  std::vector<uint8_t> chr(0x4000, 0);
  for (int y = 0; y < 8; y++) {
    chr[0x1010 + y] = 0xFF;
    chr[0x1028 + y] = 0xFF;
    chr[0x2000 + y] = chr[0x2008 + y] = 0xFF;
  }
  return chr;
}

void palette(Program& p) {
  p.ppuAddr(0x3F00);
  for (int v : {0x0F, 0x16, 0x2A, 0x12, 0x0F, 0x27, 0x27, 0x27}) p.set(0x2007, (uint8_t)v);
}

void showBackground(Program& p) {
  p.ppuAddr(0x0000);
  p.vblank();
  p.set(0x2000, 0); p.set(0x2005, 0); p.set(0x2005, 0);
  p.set(0x2001, 0x0A);
  p.stop();
}

TEST_CASE("MMC5 vertical split") {
  for (int right : {0, 1}) {
    CAPTURE(right);
    Program p;
    p.vblank(); p.vblank();
    palette(p);
    p.set(0x5104, 2);
    for (int row = 0; row < 30; row++) p.cpuFill((uint16_t)(0x5C00 + row * 32), (uint8_t)(1 + (row & 1)), 32);
    p.cpuFill(0x5FC0, 0, 64);
    p.set(0x5104, 0);
    p.set(0x5105, 0x00);
    for (int i = 0; i < 4; i++) p.ppuFill((uint16_t)(0x2000 + i * 256), 0, 256);
    p.set(0x5101, 0); p.set(0x5127, 0);
    p.set(0x5200, (uint8_t)(0x80 | (right << 6) | 16));
    p.set(0x5201, 4);
    p.set(0x5202, 1);
    showBackground(p);
    Machine m = boot({5, 0, 16, 16}, p, solidTiles());
    for (int i = 0; i < 6; i++) nes_machine_run_frame(m.get());
    const int in = right ? 128 : 8, out = right ? 8 : 128;
    for (int y : {0, 1, 3, 4, 11, 12, 100, 235, 236, 239}) {
      CAPTURE(y);
      const int colour = (((y + 4) % 240) / 8) & 1 ? 0x2A : 0x16;
      CHECK(pixel(m, in, y) == colour);
      CHECK(pixel(m, in + 119, y) == colour);
      CHECK(pixel(m, out, y) == 0x0F);
    }
    CHECK(pixel(m, right ? 127 : 0, 0) == (right ? 0x0F : 0x16));
  }
}

TEST_CASE("MMC5 extended attributes") {
  Program p;
  p.vblank(); p.vblank();
  palette(p);
  p.set(0x5104, 2);
  for (int i = 0; i < 4; i++) p.cpuFill((uint16_t)(0x5C00 + i * 256), 0x02, 256);   // bank 2, palette 0
  p.cpuFill(0x5C20, 0x42, 16);                                                      // row 1: palette 1
  p.set(0x5104, 1);
  p.set(0x5105, 0x00);
  for (int i = 0; i < 4; i++) p.ppuFill((uint16_t)(0x2000 + i * 256), 0, 256);
  showBackground(p);
  Machine m = boot({5, 0, 16, 16}, p, solidTiles());
  for (int i = 0; i < 6; i++) nes_machine_run_frame(m.get());
  CHECK(pixel(m, 0, 0) == 0x12);
  CHECK(pixel(m, 255, 7) == 0x12);
  CHECK(pixel(m, 0, 8) == 0x27);
  CHECK(pixel(m, 127, 15) == 0x27);
  CHECK(pixel(m, 128, 8) == 0x12);
  CHECK(pixel(m, 100, 200) == 0x12);
  CHECK((int)nes_debug_ppu_peek(m.get(), 0x2000) == 0);
}

TEST_CASE("every mapper's state hooks round-trip") {
  for (int mapper : kMappers) {
    CAPTURE(mapper);
    const Spec spec{mapper, 0, 32, 128, mapper == 5 ? 65536u : 32768u};
    Cart a(spec), b(spec);
    uint32_t seed = 12345u + (uint32_t)mapper;
    auto rnd = [&] { return seed = seed * 1103515245u + 12345u, seed >> 8; };
    auto exercise = [&](Cart& c, int n) {
      while (n--) {
        const uint16_t addr = (uint16_t)(0x5000 + rnd() % 0xB000);
        c.w(addr, (uint8_t)rnd());
        const uint16_t paddr = (uint16_t)(rnd() % 0x3F00);
        const unsigned flags = 1u << (rnd() % 3);
        if (c.c.ops->ppu_addr) c.c.ops->ppu_addr(&c.c, paddr, 0);
        c.pr(paddr, flags | (rnd() & NES_PPU_TALL));
        if (c.c.ops->cpu_clock) c.clocks((int)(rnd() % 5));
      }
    };
    for (int round = 0; round < 20; round++) {
      exercise(a, 50 + round * 7);
      ZXW w, again;
      zxw_init(&w);
      zxw_init(&again);
      if (a.c.ops->save) a.c.ops->save(&a.c, &w);
      CHECK((a.c.ops->save == nullptr) == (a.c.ops->load == nullptr));
      if (a.c.ops->load) {
        ZXR r;
        zxr_init(&r, w.p, w.n);
        CHECK(a.c.ops->load(&b.c, &r) == 1);
        CHECK(r.pos == w.n);
        b.c.ops->save(&b.c, &again);
        CHECK(again.n == w.n);
        CHECK(std::memcmp(again.p, w.p, w.n) == 0);
        zxr_init(&r, w.p, w.n - 1);
        CHECK(a.c.ops->load(&b.c, &r) == 0);
        zxr_init(&r, w.p, w.n);
        a.c.ops->load(&b.c, &r);
        CHECK(std::memcmp(a.c.prg_map, b.c.prg_map, sizeof a.c.prg_map) == 0);
        CHECK(std::memcmp(a.c.chr_map, b.c.chr_map, sizeof a.c.chr_map) == 0);
        CHECK(std::memcmp(a.c.nt_map, b.c.nt_map, sizeof a.c.nt_map) == 0);
        CHECK(a.c.ram_map == b.c.ram_map);
        CHECK(a.c.ram_enabled == b.c.ram_enabled);
        CHECK(a.c.ram_writable == b.c.ram_writable);
        CHECK(a.c.irq == b.c.irq);
      }
      zxw_free(&w);
      zxw_free(&again);
    }
    // Hostile states: any bytes must leave the cartridge usable (run with ASan).
    if (a.c.ops->load) {
      std::vector<uint8_t> junk(0x600);
      for (int round = 0; round < 200; round++) {
        for (auto& x : junk) x = round == 0 ? 0xFF : (uint8_t)rnd();
        ZXR r;
        zxr_init(&r, junk.data(), junk.size());
        a.c.ops->load(&a.c, &r);
        for (unsigned addr = 0x4020; addr < 0x10000; addr += 0x3FD) a.r((uint16_t)addr);
        for (unsigned addr = 0; addr < 0x3F00; addr += 0x7F)
          a.pr((uint16_t)addr, (1u << (rnd() % 3)) | (rnd() & NES_PPU_TALL));
        exercise(a, 3);
      }
    }
  }
}
