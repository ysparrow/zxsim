// Port of Tests/Z80Tests/ZexTests.swift (opt-in: ZEXALL=1)
#include <chrono>
#include "../test_util.h"
#include "test_machine.h"

namespace {
void runZex(const char* name) {
  if (!zxt::env_set("ZEXALL")) {
    MESSAGE("SKIPPED: set ZEXALL=1 to run the (long) zexdoc/zexall exercisers; use a release build");
    return;
  }
  std::vector<uint8_t> program;
  REQUIRE(zxt::read_file(zx_resource(name), program));
  std::vector<uint8_t> mem(65536, 0);
  for (size_t i = 0; i < program.size(); i++) mem[0x100 + i] = program[i];
  mem[5] = 0xC9;
  mem[0] = 0x76;

  Z80Bus bus{};
  bus.ctx = mem.data();
  bus.fetch = [](void* c, uint16_t a) -> uint8_t { return static_cast<uint8_t*>(c)[a]; };
  bus.read = [](void* c, uint16_t a) -> uint8_t { return static_cast<uint8_t*>(c)[a]; };
  bus.write = [](void* c, uint16_t a, uint8_t v) { static_cast<uint8_t*>(c)[a] = v; };
  bus.in = [](void*, uint16_t) -> uint8_t { return 0xFF; };
  bus.out = [](void*, uint16_t, uint8_t) {};
  Z80 cpu{};
  z80_init(&cpu, &bus);
  cpu.pc = 0x100;
  cpu.sp = 0xFFF0;

  std::string text;
  uint64_t steps = 0;
  auto start = std::chrono::steady_clock::now();
  while (true) {
    uint16_t pc = cpu.pc;
    if (pc == 5) {
      uint8_t fn = (uint8_t)(cpu.bc & 0xFF);
      if (fn == 2) {
        text.push_back((char)(cpu.de & 0xFF));
      } else if (fn == 9) {
        int a = cpu.de;
        while (mem[a & 0xFFFF] != 0x24) { text.push_back((char)mem[a & 0xFFFF]); a++; }
      }
    } else if (pc == 0) {
      break;
    }
    z80_step(&cpu);
    steps++;
  }
  double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  std::printf("%s\n%s: %llu instructions in %.1f s\n", text.c_str(), name, (unsigned long long)steps, secs);
  CHECK_MESSAGE(text.find("ERROR") == std::string::npos, name << " reported errors");
  CHECK(text.find("Tests complete") != std::string::npos);
  int ok = 0;
  for (size_t p = text.find("OK\r\n"); p != std::string::npos; p = text.find("OK\r\n", p + 1)) ok++;
  for (size_t p = text.find("OK\n"); p != std::string::npos; p = text.find("OK\n", p + 1)) ok++;
  CHECK_MESSAGE(ok == 67, name << ": expected 67 passing test groups");
}
}  // namespace

TEST_CASE("ZexTests: testZexdoc") { runZex("zexdoc.com"); }
TEST_CASE("ZexTests: testZexall") { runZex("zexall.com"); }
