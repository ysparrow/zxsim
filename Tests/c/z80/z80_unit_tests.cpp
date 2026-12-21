// Port of Tests/Z80Tests/Z80UnitTests.swift
#include <memory>
#include "../test_util.h"
#include "test_machine.h"

#define EQ(a, b) CHECK((long long)(a) == (long long)(b))
#define NE(a, b) CHECK((long long)(a) != (long long)(b))

namespace {
using MP = std::unique_ptr<Machine>;

MP machine(const std::vector<uint8_t>& code, int org = 0x8000, bool delay = false) {
  auto m = std::make_unique<Machine>(delay);
  m->load(code, org);
  m->cpu->pc = (uint16_t)org;
  m->cpu->sp = 0xF000;
  return m;
}

std::pair<uint8_t, uint8_t> daaReference(uint8_t a, uint8_t f) {
  uint8_t lo = a & 0x0F;
  uint8_t diff = 0;
  if ((f & Fl::h) != 0 || lo > 9) diff |= 0x06;
  bool carry = (f & Fl::c) != 0;
  if (carry || a > 0x99) { diff |= 0x60; carry = true; }
  bool sub = (f & Fl::n) != 0;
  uint8_t r = sub ? (uint8_t)(a - diff) : (uint8_t)(a + diff);
  uint8_t nf = (uint8_t)((r & (Fl::s | Fl::x | Fl::y)) | (r == 0 ? Fl::z : 0) | (sub ? Fl::n : 0) | (carry ? Fl::c : 0));
  int bits = 0;
  for (int k = 0; k < 8; k++) bits += (r >> k) & 1;
  if (bits % 2 == 0) nf |= Fl::p;
  bool hset = sub ? ((f & Fl::h) != 0 && lo < 6) : (lo > 9);
  if (hset) nf |= Fl::h;
  return {r, nf};
}
}  // namespace

TEST_SUITE_BEGIN("Z80UnitTests");

TEST_CASE("testAddFlags") {
  auto m = machine({0xC6, 0x01});
  m->a(0x7F); m->f(0);
  m->step();
  EQ(m->a(), 0x80);
  EQ(m->f(), Fl::s | Fl::h | Fl::p);
  auto m2 = machine({0xC6, 0xFF});
  m2->a(0x01); m2->f(0);
  m2->step();
  EQ(m2->a(), 0);
  EQ(m2->f(), Fl::z | Fl::h | Fl::c);
}

TEST_CASE("testSubCpFlags") {
  auto m = machine({0xD6, 0x01});
  m->a(0x80); m->f(0);
  m->step();
  EQ(m->a(), 0x7F);
  EQ(m->f(), Fl::h | Fl::p | Fl::n | Fl::x | Fl::y);
  auto m2 = machine({0xFE, 0x28});
  m2->a(0x28); m2->f(0);
  m2->step();
  EQ(m2->a(), 0x28);
  EQ(m2->f(), Fl::z | Fl::n | Fl::x | Fl::y);
}

TEST_CASE("testIncDecKeepCarry") {
  auto m = machine({0x3C, 0x3D});
  m->a(0x7F); m->f(Fl::c);
  m->step();
  EQ(m->f(), Fl::c | Fl::s | Fl::h | Fl::p);
  m->step();
  EQ(m->a(), 0x7F);
  EQ(m->f(), Fl::c | Fl::h | Fl::p | Fl::n | Fl::x | Fl::y);
}

TEST_CASE("testNeg") {
  auto m = machine({0xED, 0x44});
  m->a(0x80); m->f(0);
  m->step();
  EQ(m->a(), 0x80);
  EQ(m->f(), Fl::s | Fl::p | Fl::n | Fl::c);
  auto m2 = machine({0xED, 0x7C});
  m2->a(1);
  EQ(m2->step(), 8);
  EQ(m2->a(), 0xFF);
}

TEST_CASE("testLogicFlags") {
  auto m = machine({0xE6, 0xF0, 0xF6, 0x01, 0xEE, 0xFF});
  m->a(0x3F); m->f(0xFF);
  m->step();
  EQ(m->a(), 0x30);
  EQ(m->f(), Fl::h | Fl::y | Fl::p);
  m->step();
  EQ(m->a(), 0x31);
  EQ(m->f(), Fl::y);
  m->step();
  EQ(m->a(), 0xCE);
  EQ(m->f(), Fl::s | Fl::x);
}

TEST_CASE("testRotatesA") {
  auto m = machine({0x07, 0x0F, 0x17, 0x1F});
  m->a(0x81); m->f(Fl::s | Fl::z | Fl::p);
  m->step();
  EQ(m->a(), 0x03);
  EQ(m->f() & Fl::c, Fl::c);
  EQ(m->f() & (Fl::s | Fl::z | Fl::p), Fl::s | Fl::z | Fl::p);
  m->step();
  EQ(m->a(), 0x81);
  m->f(Fl::c);
  m->step();
  EQ(m->a(), 0x03);
  EQ(m->f() & Fl::c, Fl::c);
  m->step();
  EQ(m->a(), 0x81);
}

TEST_CASE("testAdc16Sbc16") {
  auto m = machine({0xED, 0x4A, 0xED, 0x42});
  m->cpu->hl = 0x7FFF; m->cpu->bc = 0x0000; m->f(Fl::c);
  EQ(m->step(), 15);
  EQ(m->cpu->hl, 0x8000);
  EQ(m->f(), Fl::s | Fl::h | Fl::p);
  EQ(m->cpu->wz, 0x8000);
  m->f(0);
  m->cpu->hl = 0x8000; m->cpu->bc = 0x0001;
  m->step();
  EQ(m->cpu->hl, 0x7FFF);
  EQ(m->f(), Fl::h | Fl::p | Fl::n | Fl::x | Fl::y);
}

TEST_CASE("testDAAExhaustive") {
  auto m = machine({0x27});
  for (int a = 0; a <= 255; a++) {
    for (int f = 0; f <= 255; f++) {
      m->cpu->pc = 0x8000;
      m->a((uint8_t)a); m->f((uint8_t)f);
      m->step();
      auto [ra, rf] = daaReference((uint8_t)a, (uint8_t)f);
      if (m->a() != ra || m->f() != rf) {
        FAIL(zxt::fmt("DAA a=%02x f=%02x -> %02x/%02x expected %02x/%02x", a, f, m->a(), m->f(), ra, rf));
      }
    }
  }
}

TEST_CASE("testDAABcdArithmetic") {
  auto bcd = [](int v) { return (uint8_t)((v / 10) << 4 | (v % 10)); };
  auto add = machine({0x80, 0x27});
  auto sub = machine({0x90, 0x27});
  int bad = 0;
  for (int x = 0; x < 100; x++) {
    for (int y = 0; y < 100; y++) {
      add->cpu->pc = 0x8000; add->a(bcd(x)); add->b(bcd(y)); add->f(0);
      add->step(2);
      if (add->a() != bcd((x + y) % 100)) bad++;
      if ((add->f() & Fl::c) != 0 != (x + y >= 100)) bad++;
      sub->cpu->pc = 0x8000; sub->a(bcd(x)); sub->b(bcd(y)); sub->f(0);
      sub->step(2);
      if (sub->a() != bcd((x - y + 100) % 100)) bad++;
      if ((sub->f() & Fl::c) != 0 != (x < y)) bad++;
    }
  }
  EQ(bad, 0);
}

TEST_CASE("testLDIR") {
  auto m = machine({0xED, 0xB0});
  for (int i = 0; i < 5; i++) m->mem[0x9000 + i] = (uint8_t)(0x10 + i);
  m->cpu->hl = 0x9000; m->cpu->de = 0xA000; m->cpu->bc = 5;
  m->cpu->block_quirks = 0;
  uint32_t t = 0;
  int n = 0;
  while (m->cpu->bc != 0) { t += m->step(); n++; }
  EQ(n, 5);
  EQ(t, 4 * 21 + 16);
  for (int i = 0; i < 5; i++) EQ(m->mem[0xA000 + i], 0x10 + i);
  EQ(m->cpu->hl, 0x9005);
  EQ(m->cpu->de, 0xA005);
  EQ(m->cpu->pc, 0x8002);
  EQ(m->f() & (Fl::p | Fl::h | Fl::n), 0);
}

TEST_CASE("testLDDRBackwards") {
  auto m = machine({0xED, 0xB8});
  for (int i = 0; i < 3; i++) m->mem[0x9000 - i] = (uint8_t)(0x40 + i);
  m->cpu->hl = 0x9000; m->cpu->de = 0xA000; m->cpu->bc = 3;
  while (m->cpu->bc != 0) m->step();
  for (int i = 0; i < 3; i++) EQ(m->mem[0xA000 - i], 0x40 + i);
  EQ(m->cpu->hl, 0x8FFD);
}

TEST_CASE("testLDIRRepeatXYFromPC") {
  auto run = [](uint8_t quirks) {
    auto m = machine({0xED, 0xB0}, 0x2800);
    m->mem[0x9000] = 0; m->a(0);
    m->cpu->hl = 0x9000; m->cpu->de = 0xA000; m->cpu->bc = 2;
    m->cpu->block_quirks = quirks;
    m->step();
    EQ(m->cpu->pc, 0x2800);
    EQ(m->cpu->wz, 0x2801);
    return m->f();
  };
  EQ(run(0) & (Fl::x | Fl::y), 0);
  EQ(run(1) & (Fl::x | Fl::y), Fl::x | Fl::y);
}

TEST_CASE("testCPIR") {
  auto m = machine({0xED, 0xB1});
  uint8_t data[] = {1, 2, 3, 0x33, 5, 6};
  for (int i = 0; i < 6; i++) m->mem[0x9000 + i] = data[i];
  m->a(0x33);
  m->cpu->hl = 0x9000; m->cpu->bc = 6;
  uint32_t t = 0;
  do { t += m->step(); } while (m->cpu->pc == 0x8000);
  EQ(t, 3 * 21 + 16);
  EQ(m->cpu->hl, 0x9004);
  EQ(m->cpu->bc, 2);
  NE(m->f() & Fl::z, 0);
  NE(m->f() & Fl::p, 0);
  NE(m->f() & Fl::n, 0);
}

TEST_CASE("testINIRandOTIR") {
  auto m = machine({0xED, 0xB2, 0xED, 0xB3});
  uint8_t next = 0x50;
  m->portIn = [&next](uint16_t) { next++; return next; };
  m->cpu->hl = 0x9000; m->cpu->bc = 0x0310;
  uint32_t t = 0;
  do { t += m->step(); } while (m->cpu->pc == 0x8000);
  EQ(t, 2 * 21 + 16);
  EQ(m->mem[0x9000], 0x51); EQ(m->mem[0x9001], 0x52); EQ(m->mem[0x9002], 0x53);
  EQ(m->b(), 0);
  NE(m->f() & Fl::z, 0);
  m->cpu->hl = 0x9000; m->cpu->bc = 0x0320;
  t = 0;
  do { t += m->step(); } while (m->cpu->pc == 0x8002);
  EQ(t, 2 * 21 + 16);
  REQUIRE(m->outs.size() == 3);
  EQ(m->outs[0].second, 0x51); EQ(m->outs[1].second, 0x52); EQ(m->outs[2].second, 0x53);
  EQ(m->outs[0].first, 0x0220); EQ(m->outs[1].first, 0x0120); EQ(m->outs[2].first, 0x0020);
}

TEST_CASE("testIM1Interrupt") {
  auto m = machine({0x00, 0x00});
  m->cpu->iff1 = 1; m->cpu->iff2 = 1; m->cpu->im = 1;
  m->cpu->r = 5;
  m->mem[0x38] = 0x00;
  z80_set_int(m->cpu, 1);
  EQ(m->step(), 13);
  EQ(m->cpu->pc, 0x38);
  EQ(m->cpu->sp, 0xEFFE);
  EQ(m->mem[0xEFFF], 0x80); EQ(m->mem[0xEFFE], 0x00);
  EQ(m->cpu->iff1, 0); EQ(m->cpu->iff2, 0);
  EQ(m->cpu->r, 6);
  EQ(m->cpu->wz, 0x38);
}

TEST_CASE("testIM2Interrupt") {
  auto m = machine({0x00});
  m->cpu->iff1 = 1; m->cpu->iff2 = 1; m->cpu->im = 2;
  m->cpu->i = 0x90;
  m->cpu->data_bus = 0x20;
  m->mem[0x9020] = 0x34; m->mem[0x9021] = 0x12;
  z80_set_int(m->cpu, 1);
  EQ(m->step(), 19);
  EQ(m->cpu->pc, 0x1234);
  auto m2 = machine({0x00});
  m2->cpu->iff1 = 1; m2->cpu->im = 2; m2->cpu->i = 0x90;
  m2->mem[0x90FF] = 0x78; m2->mem[0x9100] = 0x56;
  z80_set_int(m2->cpu, 1);
  m2->step();
  EQ(m2->cpu->pc, 0x5678);
}

TEST_CASE("testIM0Interrupt") {
  auto m = machine({0x00});
  m->cpu->iff1 = 1; m->cpu->im = 0;
  z80_set_int(m->cpu, 1);
  EQ(m->step(), 13);
  EQ(m->cpu->pc, 0x38);
  auto m2 = machine({0x00});
  m2->cpu->iff1 = 1; m2->cpu->im = 0; m2->cpu->data_bus = 0xD7;
  z80_set_int(m2->cpu, 1);
  m2->step();
  EQ(m2->cpu->pc, 0x10);
}

TEST_CASE("testInterruptNotAcceptedWhenDisabledAndLevelTriggered") {
  auto m = machine({0x00, 0x00, 0x00});
  z80_set_int(m->cpu, 1);
  m->cpu->im = 1;
  m->step();
  EQ(m->cpu->pc, 0x8001);
  m->cpu->iff1 = 1;
  m->step();
  EQ(m->cpu->pc, 0x38);
  z80_set_int(m->cpu, 0);
  m->cpu->iff1 = 1;
  m->mem[0x38] = 0;
  m->step();
  EQ(m->cpu->pc, 0x39);
}

TEST_CASE("testEIDelay") {
  auto m = machine({0xFB, 0x00, 0x00});
  m->cpu->im = 1;
  z80_set_int(m->cpu, 1);
  m->step();
  EQ(m->cpu->iff1, 1);
  m->step();
  EQ(m->cpu->pc, 0x8002);
  m->step();
  EQ(m->cpu->pc, 0x38);
  EQ(m->mem[0xEFFE], 0x02); EQ(m->mem[0xEFFF], 0x80);
  auto m2 = machine({0xFB, 0xFB, 0xFB, 0x00});
  m2->cpu->im = 1;
  z80_set_int(m2->cpu, 1);
  m2->step(3);
  EQ(m2->cpu->pc, 0x8003);
  auto m3 = machine({0xFB, 0xF3, 0x00});
  m3->cpu->im = 1;
  z80_set_int(m3->cpu, 1);
  m3->step(3);
  EQ(m3->cpu->pc, 0x8003);
}

TEST_CASE("testHaltAndInterruptLeavesHalt") {
  auto m = machine({0x76, 0x00});
  m->cpu->iff1 = 1; m->cpu->im = 1;
  m->cpu->r = 0;
  EQ(m->step(), 4);
  EQ(m->cpu->halted, 1);
  EQ(m->cpu->pc, 0x8000);
  EQ(m->step(), 4);
  EQ(m->step(), 4);
  EQ(m->cpu->r, 3);
  EQ(m->cpu->pc, 0x8000);
  z80_set_int(m->cpu, 1);
  EQ(m->step(), 13);
  EQ(m->cpu->halted, 0);
  EQ(m->cpu->pc, 0x38);
  EQ(m->mem[0xEFFE], 0x01); EQ(m->mem[0xEFFF], 0x80);
}

TEST_CASE("testHaltStaysHaltedWithoutInterrupts") {
  auto m = machine({0x76});
  m->step(10);
  EQ(m->cpu->halted, 1);
  EQ(m->cpu->tstates, 40);
}

TEST_CASE("testNMI") {
  auto m = machine({0x00});
  m->cpu->iff1 = 1; m->cpu->iff2 = 1;
  z80_nmi(m->cpu);
  EQ(m->step(), 11);
  EQ(m->cpu->pc, 0x66);
  EQ(m->cpu->iff1, 0);
  EQ(m->cpu->iff2, 1);
  m->load({0xED, 0x45}, 0x66);
  EQ(m->step(), 14);
  EQ(m->cpu->iff1, 1);
  EQ(m->cpu->pc, 0x8000);
}

TEST_CASE("testLdAIInterruptedClearsParity") {
  auto m = machine({0xED, 0x57, 0x00});
  m->cpu->iff1 = 1; m->cpu->iff2 = 1; m->cpu->im = 1;
  m->step();
  NE(m->f() & Fl::p, 0);
  z80_set_int(m->cpu, 1);
  m->step();
  EQ(m->f() & Fl::p, 0);
}

TEST_CASE("testRIncrements") {
  auto m = machine({0x00, 0xDD, 0x21, 0x00, 0x00, 0xCB, 0x00, 0xDD, 0xCB, 0x05, 0x06, 0xED, 0x44, 0xDD, 0xDD, 0x00});
  m->cpu->r = 0;
  m->step(); EQ(m->cpu->r, 1);
  m->step(); EQ(m->cpu->r, 3);
  m->step(); EQ(m->cpu->r, 5);
  m->step(); EQ(m->cpu->r, 7);
  m->step(); EQ(m->cpu->r, 9);
  m->step(); EQ(m->cpu->r, 12);
}

TEST_CASE("testRBit7Preserved") {
  auto m = machine({0x00, 0x00});
  m->cpu->r = 0xFF;
  m->step(); EQ(m->cpu->r, 0x80);
  m->cpu->r = 0x7F;
  m->step(); EQ(m->cpu->r, 0x00);
}

TEST_CASE("testLdAR_LdRA") {
  auto m = machine({0xED, 0x5F, 0x3E, 0x85, 0xED, 0x4F, 0x00, 0xED, 0x5F});
  m->cpu->r = 0;
  EQ(m->step(), 9);
  EQ(m->a(), 2);
  m->step();
  m->step();
  EQ(m->cpu->r, 0x85);
  m->step();
  m->step();
  EQ(m->a(), 0x88);
}

TEST_CASE("testMemptrLoadsAndJumps") {
  auto m = machine({0x0A, 0x12, 0xC3, 0x34, 0x12});
  m->cpu->bc = 0x4000; m->cpu->de = 0x5000; m->a(0x77);
  m->step();
  EQ(m->cpu->wz, 0x4001);
  m->a(0x77);
  m->step();
  EQ(m->cpu->wz, 0x7701);
  m->step();
  EQ(m->cpu->wz, 0x1234);
  EQ(m->cpu->pc, 0x1234);
}

TEST_CASE("testMemptrConditionalJumpAndCall") {
  auto m = machine({0xCA, 0x00, 0x20, 0xC4, 0x00, 0x30});
  m->f(0);
  m->step();
  EQ(m->cpu->wz, 0x2000);
  EQ(m->cpu->pc, 0x8003);
  m->step();
  EQ(m->cpu->wz, 0x3000);
  EQ(m->cpu->pc, 0x3000);
}

TEST_CASE("testBitHLUsesMemptrForXY") {
  auto m = machine({0xCB, 0x46});
  m->cpu->hl = 0x9000; m->mem[0x9000] = 0x01;
  m->cpu->wz = 0x2800;
  m->f(0);
  EQ(m->step(), 12);
  EQ(m->f(), Fl::h | Fl::x | Fl::y);
  m->cpu->pc = 0x8000; m->cpu->wz = 0x0000;
  m->step();
  EQ(m->f(), Fl::h);
  auto m2 = machine({0xCB, 0x78});
  m2->b(0xA8); m2->f(0);
  m2->step();
  EQ(m2->f(), Fl::h | Fl::s | Fl::x | Fl::y);
}

TEST_CASE("testBitIndexedUsesEffectiveAddress") {
  auto m = machine({0xDD, 0xCB, 0x05, 0x46});
  m->cpu->ix = 0x27FB;
  m->mem[0x2800] = 0; m->f(0);
  EQ(m->step(), 20);
  EQ(m->cpu->wz, 0x2800);
  EQ(m->f(), Fl::h | Fl::z | Fl::p | Fl::x | Fl::y);
}

TEST_CASE("testMemptrBlockAndEx") {
  auto m = machine({0x09, 0xE3});
  m->cpu->hl = 0x1000;
  m->step();
  EQ(m->cpu->wz, 0x1001);
  m->mem[0xF000] = 0xCD; m->mem[0xF001] = 0xAB;
  m->step();
  EQ(m->cpu->wz, 0xABCD);
  EQ(m->cpu->hl, 0xABCD);
}

TEST_CASE("testScfQuirk") {
  auto m = machine({0x00, 0x37});
  m->a(0); m->f(Fl::x | Fl::y);
  m->step(2);
  EQ(m->f() & (Fl::x | Fl::y), Fl::x | Fl::y);
  auto m2 = machine({0xA7, 0x37});
  m2->a(0); m2->f(Fl::x | Fl::y);
  m2->step(2);
  EQ(m2->f() & (Fl::x | Fl::y), 0);
  auto m3 = machine({0xA7, 0x3F});
  m3->a(0x28); m3->f(0);
  m3->step(2);
  EQ(m3->f() & (Fl::x | Fl::y), Fl::x | Fl::y);
  EQ(m3->f() & Fl::c, Fl::c);
  EQ(m3->f() & Fl::h, 0);
}

TEST_CASE("testPrefixChainAndTiming") {
  auto m = machine({0xDD, 0xDD, 0x21, 0x34, 0x12, 0xFD, 0x21, 0x78, 0x56, 0xDD, 0x00, 0xDD, 0xED, 0x44});
  EQ(m->step(), 18);
  EQ(m->cpu->ix, 0x1234);
  EQ(m->step(), 14);
  EQ(m->cpu->iy, 0x5678);
  EQ(m->step(), 8);
  m->a(1);
  EQ(m->step(), 12);
  EQ(m->a(), 0xFF);
}

TEST_CASE("testIndexHalves") {
  auto m = machine({0xDD, 0x26, 0x12, 0xDD, 0x2E, 0x34, 0xDD, 0x7C, 0xDD, 0x85, 0xDD, 0x24, 0xFD, 0x66, 0x02});
  EQ(m->step(), 11);
  m->step();
  EQ(m->cpu->ix, 0x1234);
  m->step();
  EQ(m->a(), 0x12);
  EQ(m->step(), 8);
  EQ(m->a(), 0x46);
  m->step();
  EQ(m->cpu->ix, 0x1334);
  m->cpu->iy = 0x9000; m->mem[0x9002] = 0xEE;
  EQ(m->step(), 19);
  EQ(m->cpu->hl >> 8, 0xEE);
  EQ(m->cpu->iy, 0x9000);
}

TEST_CASE("testIndexedTimings") {
  auto m = machine({0xDD, 0x7E, 0x01, 0xDD, 0x77, 0x01, 0xDD, 0x36, 0x01, 0x55, 0xDD, 0x34, 0x01,
                    0xDD, 0x86, 0x01, 0xDD, 0xE5, 0xDD, 0xE1, 0xDD, 0xE3, 0xDD, 0xE9});
  m->cpu->ix = 0x9000;
  uint32_t expected[] = {19, 19, 19, 23, 19, 15, 14, 23, 8};
  for (uint32_t e : expected) EQ(m->step(), e);
  EQ(m->mem[0x9001], 0x56);
}

TEST_CASE("testDDCBRegisterCopyAndSLL") {
  auto m = machine({0xDD, 0xCB, 0x05, 0x00, 0xDD, 0xCB, 0x05, 0x36, 0xFD, 0xCB, 0x05, 0xC7,
                    0xDD, 0xCB, 0x05, 0x86, 0xDD, 0xCB, 0x05, 0x46});
  m->cpu->ix = 0x9000; m->cpu->iy = 0x9000;
  m->mem[0x9005] = 0x81;
  EQ(m->step(), 23);
  EQ(m->mem[0x9005], 0x03);
  EQ(m->b(), 0x03);
  EQ(m->f() & Fl::c, Fl::c);
  m->step();
  EQ(m->mem[0x9005], 0x07);
  m->a(0);
  m->step();
  EQ(m->mem[0x9005], 0x07);
  EQ(m->a(), 0x07);
  m->step();
  EQ(m->mem[0x9005], 0x06);
  m->step();
  EQ(m->f() & Fl::z, Fl::z);
}

TEST_CASE("testEDMirrorsAndNops") {
  auto m = machine({0xED, 0x77, 0xED, 0x4C, 0xED, 0x5E, 0xED, 0x6E, 0xED, 0x76, 0xED, 0xFF});
  EQ(m->step(), 8);
  m->a(3);
  m->step();
  EQ(m->a(), 0xFD);
  m->step(); EQ(m->cpu->im, 2);
  m->step(); EQ(m->cpu->im, 0);
  m->step(); EQ(m->cpu->im, 1);
  EQ(m->step(), 8);
}

TEST_CASE("testOutC0AndInFC") {
  auto m = machine({0xED, 0x71, 0xED, 0x70});
  m->cpu->bc = 0x12FE;
  m->portIn = [](uint16_t) { return (uint8_t)0x80; };
  EQ(m->step(), 12);
  REQUIRE(!m->outs.empty());
  EQ(m->outs.back().first, 0x12FE); EQ(m->outs.back().second, 0);
  m->a(0x55); m->f(Fl::c);
  EQ(m->step(), 12);
  EQ(m->a(), 0x55);
  EQ(m->f(), Fl::s | Fl::c);
  EQ(m->cpu->wz, 0x12FF);
}

TEST_CASE("testExAndExx") {
  auto m = machine({0x08, 0xD9, 0xEB});
  m->cpu->af = 0x1122; m->cpu->af_ = 0x3344;
  m->cpu->bc = 1; m->cpu->bc_ = 2;
  m->cpu->de = 3; m->cpu->hl = 4;
  m->step(3);
  EQ(m->cpu->af, 0x3344); EQ(m->cpu->af_, 0x1122);
  EQ(m->cpu->bc, 2); EQ(m->cpu->bc_, 1);
  EQ(m->cpu->de, 0); EQ(m->cpu->hl, 0);
  EQ(m->cpu->de_, 3); EQ(m->cpu->hl_, 4);
}

TEST_CASE("testBasicInstructionTimings") {
  struct Case { std::vector<uint8_t> code; uint32_t expected; };
  std::vector<Case> cases = {
      {{0x00}, 4}, {{0x01, 0, 0}, 10}, {{0x03}, 6}, {{0x09}, 11}, {{0x34}, 11},
      {{0x36, 0}, 10}, {{0x3A, 0, 0x90}, 13}, {{0x22, 0, 0x90}, 16}, {{0x32, 0, 0x90}, 13},
      {{0xC5}, 11}, {{0xC1}, 10}, {{0xC9}, 10}, {{0xCD, 0, 0x90}, 17},
      {{0xC0}, 11}, {{0xC8}, 5}, {{0xC3, 0, 0x90}, 10}, {{0xE3}, 19}, {{0xF9}, 6},
      {{0xD3, 0xFE}, 11}, {{0xDB, 0xFE}, 11}, {{0xCB, 0x00}, 8}, {{0xCB, 0x06}, 15},
      {{0xCB, 0x46}, 12}, {{0xED, 0xA0}, 16}, {{0xED, 0xA1}, 16}, {{0xED, 0xA2}, 16},
      {{0xED, 0xA3}, 16}, {{0xED, 0x67}, 18}, {{0xED, 0x43, 0, 0x90}, 20}, {{0xED, 0x47}, 9},
      {{0xFF}, 11}, {{0x10, 0x05}, 13}, {{0x18, 0x05}, 12}, {{0x20, 0x05}, 12}, {{0x28, 0x05}, 7},
  };
  for (auto& c : cases) {
    auto m = machine(c.code);
    m->f(0);
    m->cpu->bc = 0x0201;
    INFO("opcode " << (int)c.code[0]);
    EQ(m->step(), c.expected);
  }
  auto m = machine({0x10, 0x05}); m->cpu->bc = 0x0100;
  EQ(m->step(), 8);
}

TEST_CASE("testCallbackTimes") {
  auto m = machine({0x3A, 0x00, 0x90, 0x32, 0x01, 0x90});
  m->recording = true;
  m->step(2);
  std::vector<Ev> exp = {
      evFetch(0x8000, 0x3A, 4), evRead(0x8001, 0x00, 7), evRead(0x8002, 0x90, 10), evRead(0x9000, 0, 13),
      evFetch(0x8003, 0x32, 17), evRead(0x8004, 0x01, 20), evRead(0x8005, 0x90, 23), evWrite(0x9001, 0, 26),
  };
  CHECK(m->log == exp);
}

TEST_CASE("testIOCallbackTimesAndContentionPattern") {
  auto m = machine({0xD3, 0xFE, 0xDB, 0xFE}, 0x8000, true);
  m->recording = true;
  m->a(0x10);
  m->step(2);
  std::vector<Ev> exp = {
      evDelay(0x8000, 0), evFetch(0x8000, 0xD3, 4),
      evDelay(0x8001, 4), evRead(0x8001, 0xFE, 7),
      evPortOut(0x10FE, 0x10, 8), evDelay(0x4000 | (0x10FE & 0x3FFF), 8),
      evDelay(0x8002, 11), evFetch(0x8002, 0xDB, 15),
      evDelay(0x8003, 15), evRead(0x8003, 0xFE, 18),
      evPortIn(0x10FE, 0x10, 19), evDelay(0x50FE, 19),
  };
  CHECK(m->log == exp);
  EQ(m->cpu->tstates, 22);

  auto m2 = machine({0xED, 0x78}, 0x8000, true);
  m2->cpu->bc = 0x40FF;
  m2->recording = true;
  m2->step();
  int delays = 0;
  for (auto& e : m2->log) if (e.kind == EvKind::Delay && e.addr == 0x40FF) delays++;
  EQ(delays, 4);
  EQ(m2->cpu->tstates, 12);

  auto m3 = machine({0xED, 0x78}, 0x8000, true);
  m3->cpu->bc = 0x10FF;
  m3->recording = true;
  m3->step();
  bool any = false;
  for (auto& e : m3->log) if (e.kind == EvKind::Delay && (e.addr == 0x10FF || e.addr == 0x50FF)) any = true;
  CHECK_FALSE(any);
  EQ(m3->cpu->tstates, 12);
}

TEST_CASE("testContentionDelaysAreApplied") {
  auto m = machine({0x00}, 0x4000, true);
  m->delayFn = [](uint16_t a, uint32_t) -> uint32_t { return (a & 0xC000) == 0x4000 ? 3 : 0; };
  EQ(m->step(), 7);
  auto m2 = machine({0x77}, 0x8000, true);
  m2->delayFn = [](uint16_t a, uint32_t) -> uint32_t { return (a & 0xC000) == 0x4000 ? 3 : 0; };
  m2->cpu->hl = 0x5000;
  EQ(m2->step(), 10);
  auto m3 = machine({0x09}, 0x8000, true);
  m3->delayFn = [](uint16_t a, uint32_t) -> uint32_t { return (a & 0xC000) == 0x4000 ? 1 : 0; };
  m3->cpu->i = 0x40;
  EQ(m3->step(), 11 + 7);
  auto m4 = machine({0x00, 0x00}, 0x8000, true);
  std::vector<uint32_t> seen;
  m4->delayFn = [&seen](uint16_t, uint32_t t) -> uint32_t { seen.push_back(t); return 2; };
  m4->step(2);
  CHECK(seen == std::vector<uint32_t>{0, 6});
}

TEST_CASE("testIndependentInstances") {
  auto a = machine({0x3C, 0x3C, 0x3C});
  auto b = machine({0x3D, 0x3D, 0x3D});
  a->a(0); b->a(10);
  for (int i = 0; i < 3; i++) { a->step(); b->step(); }
  EQ(a->a(), 3);
  EQ(b->a(), 7);
  EQ(a->cpu->tstates, 12);
  EQ(b->cpu->tstates, 12);
}

TEST_SUITE_END();
