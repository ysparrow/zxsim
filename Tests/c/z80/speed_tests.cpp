// Port of Tests/Z80Tests/SpeedTests.swift
#include <chrono>
#include "../test_util.h"
#include "test_machine.h"

TEST_CASE("SpeedTests: testThroughput") {
  std::vector<uint8_t> mem(65536, 0);
  const uint8_t prog[] = {0x21, 0x00, 0x90, 0x11, 0x00, 0xA0, 0x01, 0x00, 0x01, 0xED, 0xB0,
                          0x06, 0x00, 0x80, 0x23, 0x10, 0xFC,
                          0xF5, 0xF1, 0xA9, 0x32, 0x00, 0x90, 0x3A, 0x01, 0x90,
                          0xCD, 0x20, 0x80, 0xC3, 0x00, 0x80};
  for (size_t i = 0; i < sizeof prog; i++) mem[0x8000 + i] = prog[i];
  mem[0x8020] = 0xC9;

  Z80Bus bus{};
  bus.ctx = mem.data();
  bus.fetch = [](void* c, uint16_t a) -> uint8_t { return static_cast<uint8_t*>(c)[a]; };
  bus.read = [](void* c, uint16_t a) -> uint8_t { return static_cast<uint8_t*>(c)[a]; };
  bus.write = [](void* c, uint16_t a, uint8_t v) { static_cast<uint8_t*>(c)[a] = v; };
  bus.in = [](void*, uint16_t) -> uint8_t { return 0xFF; };
  bus.out = [](void*, uint16_t, uint8_t) {};
  bus.mem_delay = [](void*, uint16_t a, uint32_t t) -> uint32_t {
    if ((a & 0xC000) != 0x4000) return 0;
    uint32_t f = t % 69888;
    if (f < 14335 || f >= 14335 + 192 * 224) return 0;
    uint32_t x = (f - 14335) % 224;
    return x < 128 ? 6 - std::min<uint32_t>(x % 8, 6) : 0;
  };
  Z80 cpu{};
  z80_init(&cpu, &bus);
  cpu.pc = 0x8000;
  cpu.sp = 0xF000;

  const uint32_t frames = 5000;
  auto start = std::chrono::steady_clock::now();
  uint64_t total = 0;
  for (uint32_t i = 0; i < frames; i++) {
    cpu.tstates = 0;
    z80_run(&cpu, 69888);
    total += cpu.tstates;
  }
  double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  double mts = (double)total / secs / 1e6;
  std::printf("Z80 speed: %.1f MT/s = %.0fx real time (%u frames in %.2f s)\n", mts, mts / 3.5, frames, secs);
  CHECK(mts / 3.5 > 10);
}
