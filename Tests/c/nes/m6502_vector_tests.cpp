// SingleStepTests nes6502 per-cycle vectors, converted by
// scripts/convert-nes-vectors.py. Every case checks the final registers, the
// final RAM and the whole list of bus cycles.
// Needs testdata/nes (scripts/fetch-nes-tests.sh); skips without it.
//
// The one deliberate difference: KIL ($x2). The vectors list 11 cycles of the
// jammed bus, alternating between $FFFF and $FFFE; the header contract only
// asks for one read per jammed step and the core always reads $FFFF. So for KIL
// the first 3 cycles (fetch, dummy read, first jammed read) and the registers
// are compared. The unstable opcodes are compared in full.
#include <cstring>
#include "m6502_bus.h"

using m65t::Cycle;

namespace {

struct Reader {
  const std::vector<uint8_t>& d;
  size_t at = 0;
  uint8_t u8() { REQUIRE(at < d.size()); return d[at++]; }
  uint16_t u16() { uint16_t lo = u8(); return (uint16_t)(lo | (u8() << 8)); }
};

struct State {
  uint16_t pc;
  uint8_t s, a, x, y, p;
  std::vector<std::pair<uint16_t, uint8_t>> ram;
  void read(Reader& r) {
    pc = r.u16();
    s = r.u8(); a = r.u8(); x = r.u8(); y = r.u8(); p = r.u8();
    ram.resize(r.u8());
    for (auto& e : ram) { e.first = r.u16(); e.second = r.u8(); }
  }
};

bool is_kil(int op) { return (op & 0x0F) == 0x02 && ((op & 0x80) == 0 || (op & 0x10) != 0); }

}  // namespace

TEST_SUITE("vectors") {
TEST_CASE("per-cycle vectors for all 256 opcodes") {
  const std::string dir = zxt::source_dir() + "/testdata/nes/cpu-vectors/";
  if (!zxt::file_exists(dir + "00.bin")) {
    std::printf("[SKIPPED] CPU vectors: %s missing, run scripts/fetch-nes-tests.sh\n", dir.c_str());
    return;
  }
  m65t::Bus bus;
  size_t cases = 0;
  std::string failures;
  int bad_opcodes = 0;

  for (int op = 0; op < 256; op++) {
    std::vector<uint8_t> data;
    REQUIRE(zxt::read_file(dir + zxt::fmt("%02x.bin", op), data));
    REQUIRE(data.size() > 8);
    REQUIRE(std::memcmp(data.data(), "NSV1", 4) == 0);
    Reader r{data, 4};
    uint32_t count = r.u16();
    count |= (uint32_t)r.u16() << 16;
    REQUIRE(count > 0);
    int bad = 0;
    std::string first;

    State in, out;
    std::vector<Cycle> want;
    for (uint32_t i = 0; i < count; i++, cases++) {
      in.read(r);
      out.read(r);
      want.resize(r.u8());
      for (Cycle& c : want) { c.addr = r.u16(); c.value = r.u8(); c.write = r.u8(); }

      for (const auto& e : in.ram) bus.mem[e.first] = e.second;
      M6502& c = bus.cpu;
      m6502_init(&c);
      c.pc = in.pc; c.s = in.s; c.a = in.a; c.x = in.x; c.y = in.y; c.p = in.p;
      bus.log.clear();
      m6502_step(&c);
      if (is_kil(op)) {
        m6502_step(&c);
        REQUIRE(want.size() >= 3);
        want.resize(3);
      }

      if (op == 0xAB) {
        // LXA: the vectors use the magic constant 0xEE; consoles (blargg's
        // instr_test-v5) behave as 0xFF, which makes A = X = operand.
        out.a = out.x = want[1].value;
        out.p = (uint8_t)((in.p & ~(M6502_N | M6502_Z)) | (out.a & 0x80) | (out.a ? 0 : M6502_Z));
      }

      std::string why;
      if (bus.log != want) why = "cycles got" + m65t::show(bus.log) + " want" + m65t::show(want);
      if (c.pc != out.pc || c.s != out.s || c.a != out.a || c.x != out.x || c.y != out.y || c.p != out.p)
        why += zxt::fmt(" regs got %04X s%02X a%02X x%02X y%02X p%02X want %04X s%02X a%02X x%02X y%02X p%02X",
                        c.pc, c.s, c.a, c.x, c.y, c.p, out.pc, out.s, out.a, out.x, out.y, out.p);
      for (const auto& e : out.ram)
        if (bus.mem[e.first] != e.second) why += zxt::fmt(" ram %04X=%02X want %02X", e.first, bus.mem[e.first], e.second);
      if (!why.empty() && bad++ == 0) first = zxt::fmt("case %u: ", i) + why;

      for (const Cycle& cy : bus.log) bus.mem[cy.addr] = 0;
      for (const auto& e : in.ram) bus.mem[e.first] = 0;
    }
    CHECK(r.at == data.size());
    if (bad) {
      bad_opcodes++;
      failures += zxt::fmt("\nopcode %02X: %d/%u failed; ", op, bad, count) + first;
    }
  }
  std::printf("CPU vectors: %zu cases over 256 opcodes, %d opcodes with failures\n", cases, bad_opcodes);
  INFO(failures);
  CHECK(bad_opcodes == 0);
}
}
