// M6502 core: cycle counts, bus sequences, interrupt timing. No downloads needed.
#include <set>
#include "m6502_bus.h"

using namespace m65t;

namespace {

// A machine at $0200 with S=$FD, I set, and the three vectors pointing at
// $8000 (NMI), $9000 (reset) and $A000 (IRQ/BRK). Handlers are NOPs.
struct Rig : Bus {
  Rig(std::initializer_list<int> program = {}) {
    for (int a = 0x8000; a < 0xC000; a++) mem[(size_t)a] = 0xEA;
    vector(0xFFFA, 0x8000);
    vector(0xFFFC, 0x9000);
    vector(0xFFFE, 0xA000);
    load(0x0200, program);
    cpu.pc = 0x0200;
    cpu.s = 0xFD;
  }
  int step() { return m6502_step(&cpu); }
  std::vector<Cycle> trace() {
    log.clear();
    step();
    return log;
  }
  void expect(const std::vector<Cycle>& want) {
    std::vector<Cycle> got = trace();
    INFO("got: " << show(got) << "\nwant:" << show(want));
    CHECK(got == want);
  }
};

struct Op { int code, cycles, cross; };   // cross: +1 on a page crossing
// All 151 official opcodes; branches are listed with the not-taken count.
const Op kOfficial[] = {
  {0x69,2,0},{0x65,3,0},{0x75,4,0},{0x6D,4,0},{0x7D,4,1},{0x79,4,1},{0x61,6,0},{0x71,5,1},
  {0x29,2,0},{0x25,3,0},{0x35,4,0},{0x2D,4,0},{0x3D,4,1},{0x39,4,1},{0x21,6,0},{0x31,5,1},
  {0x0A,2,0},{0x06,5,0},{0x16,6,0},{0x0E,6,0},{0x1E,7,0},
  {0x90,2,0},{0xB0,2,0},{0xF0,2,0},{0x30,2,0},{0xD0,2,0},{0x10,2,0},{0x50,2,0},{0x70,2,0},
  {0x24,3,0},{0x2C,4,0},{0x00,7,0},{0x18,2,0},{0xD8,2,0},{0x58,2,0},{0xB8,2,0},
  {0xC9,2,0},{0xC5,3,0},{0xD5,4,0},{0xCD,4,0},{0xDD,4,1},{0xD9,4,1},{0xC1,6,0},{0xD1,5,1},
  {0xE0,2,0},{0xE4,3,0},{0xEC,4,0},{0xC0,2,0},{0xC4,3,0},{0xCC,4,0},
  {0xC6,5,0},{0xD6,6,0},{0xCE,6,0},{0xDE,7,0},{0xCA,2,0},{0x88,2,0},
  {0x49,2,0},{0x45,3,0},{0x55,4,0},{0x4D,4,0},{0x5D,4,1},{0x59,4,1},{0x41,6,0},{0x51,5,1},
  {0xE6,5,0},{0xF6,6,0},{0xEE,6,0},{0xFE,7,0},{0xE8,2,0},{0xC8,2,0},
  {0x4C,3,0},{0x6C,5,0},{0x20,6,0},
  {0xA9,2,0},{0xA5,3,0},{0xB5,4,0},{0xAD,4,0},{0xBD,4,1},{0xB9,4,1},{0xA1,6,0},{0xB1,5,1},
  {0xA2,2,0},{0xA6,3,0},{0xB6,4,0},{0xAE,4,0},{0xBE,4,1},
  {0xA0,2,0},{0xA4,3,0},{0xB4,4,0},{0xAC,4,0},{0xBC,4,1},
  {0x4A,2,0},{0x46,5,0},{0x56,6,0},{0x4E,6,0},{0x5E,7,0},{0xEA,2,0},
  {0x09,2,0},{0x05,3,0},{0x15,4,0},{0x0D,4,0},{0x1D,4,1},{0x19,4,1},{0x01,6,0},{0x11,5,1},
  {0x48,3,0},{0x08,3,0},{0x68,4,0},{0x28,4,0},
  {0x2A,2,0},{0x26,5,0},{0x36,6,0},{0x2E,6,0},{0x3E,7,0},
  {0x6A,2,0},{0x66,5,0},{0x76,6,0},{0x6E,6,0},{0x7E,7,0},
  {0x40,6,0},{0x60,6,0},
  {0xE9,2,0},{0xE5,3,0},{0xF5,4,0},{0xED,4,0},{0xFD,4,1},{0xF9,4,1},{0xE1,6,0},{0xF1,5,1},
  {0x38,2,0},{0xF8,2,0},{0x78,2,0},
  {0x85,3,0},{0x95,4,0},{0x8D,4,0},{0x9D,5,0},{0x99,5,0},{0x81,6,0},{0x91,6,0},
  {0x86,3,0},{0x96,4,0},{0x8E,4,0},{0x84,3,0},{0x94,4,0},{0x8C,4,0},
  {0xAA,2,0},{0xA8,2,0},{0xBA,2,0},{0x8A,2,0},{0x9A,2,0},{0x98,2,0},
};

bool is_branch(int code) { return (code & 0x1F) == 0x10; }

// Runs one instruction with operand $10 $03 (abs $0310, zp $10 -> $0310);
// cross makes the index registers push the address into the next page.
int count(int code, bool cross) {
  Rig r({code, cross ? 0xF0 : 0x10, 0x03});
  r.load(0x0010, {0x10, 0x03});
  if (cross) { r.load(0x0010, {0xF0, 0x03}); r.load(0x00F0, {0xF0, 0x03}); }
  r.cpu.x = r.cpu.y = cross ? 0x20 : 0;
  if ((code & 0x1F) == 0x11) r.load(0x0200, {code, 0x10});    // (zp),Y
  // make every branch fall through
  static const uint8_t flag[4] = {M6502_N, M6502_V, M6502_C, M6502_Z};
  if (is_branch(code) && !(code & 0x20)) r.cpu.p |= flag[code >> 6];
  int n = r.step();
  CHECK(r.log.size() == (size_t)n);
  CHECK(r.cpu.cycles == (uint64_t)n);
  return n;
}

// Runs steps until the PC enters a handler page, returning the number of
// instructions that completed before the interrupt sequence.
int instructions_before(Rig& r, uint16_t handler) {
  for (int n = 0; n < 16; n++) {
    r.step();
    if (r.cpu.pc == handler) return n;
  }
  return -1;
}

uint8_t pushed_p(const Rig& r) { return r.mem[(size_t)(0x101 + r.cpu.s)]; }
uint16_t pushed_pc(const Rig& r) {
  return (uint16_t)(r.mem[(size_t)(0x102 + r.cpu.s)] | (r.mem[(size_t)(0x103 + r.cpu.s)] << 8));
}

}  // namespace

TEST_CASE("cycle counts of all official opcodes") {
  std::set<int> seen;
  for (const Op& op : kOfficial) {
    CAPTURE(op.code);
    seen.insert(op.code);
    CHECK(count(op.code, false) == op.cycles);
  }
  CHECK(seen.size() == 151);
}

TEST_CASE("page crossing costs one cycle for reads only") {
  for (const Op& op : kOfficial) {
    if (is_branch(op.code)) continue;
    CAPTURE(op.code);
    CHECK(count(op.code, true) == op.cycles + op.cross);
  }
}

TEST_CASE("taken branches: 3 cycles, 4 across a page") {
  Rig same({0xD0, 0x10});
  same.expect({R(0x200, 0xD0), R(0x201, 0x10), R(0x202, 0x00)});
  CHECK(same.cpu.pc == 0x212);

  Rig back({0xD0, 0x80});                       // $0202 - 128 = $0182
  back.expect({R(0x200, 0xD0), R(0x201, 0x80), R(0x202, 0x00), R(0x282, 0x00)});
  CHECK(back.cpu.pc == 0x182);
}

TEST_CASE("bus sequences") {
  SUBCASE("LDA abs,X across a page reads the uncorrected address") {
    Rig r({0xBD, 0xF0, 0x02});
    r.cpu.x = 0x20;
    r.mem[0x210] = 0x11;
    r.mem[0x310] = 0x22;
    r.expect({R(0x200, 0xBD), R(0x201, 0xF0), R(0x202, 0x02), R(0x210, 0x11), R(0x310, 0x22)});
    CHECK(r.cpu.a == 0x22);
  }
  SUBCASE("STA abs,X always does the dummy read") {
    Rig r({0x9D, 0x00, 0x03});
    r.cpu.x = 1;
    r.cpu.a = 0x55;
    r.mem[0x301] = 0x99;
    r.expect({R(0x200, 0x9D), R(0x201, 0x00), R(0x202, 0x03), R(0x301, 0x99), W(0x301, 0x55)});
  }
  SUBCASE("INC abs,X writes the old value back") {
    Rig r({0xFE, 0x00, 0x03});
    r.mem[0x300] = 0x41;
    r.expect({R(0x200, 0xFE), R(0x201, 0x00), R(0x202, 0x03), R(0x300, 0x41), R(0x300, 0x41),
              W(0x300, 0x41), W(0x300, 0x42)});
  }
  SUBCASE("zp,X wraps in page zero") {
    Rig r({0xB5, 0xF0});
    r.cpu.x = 0x20;
    r.mem[0x10] = 7;
    r.expect({R(0x200, 0xB5), R(0x201, 0xF0), R(0x00F0, 0), R(0x0010, 7)});
  }
  SUBCASE("LDA (zp),Y with a pointer at $FF") {
    Rig r({0xB1, 0xFF});
    r.mem[0x00FF] = 0xF0;
    r.mem[0x0000] = 0x03;
    r.cpu.y = 0x20;
    r.mem[0x410] = 9;
    r.expect({R(0x200, 0xB1), R(0x201, 0xFF), R(0x00FF, 0xF0), R(0x0000, 0x03), R(0x310, 0),
              R(0x410, 9)});
  }
  SUBCASE("JSR") {
    Rig r({0x20, 0x34, 0x12});
    r.expect({R(0x200, 0x20), R(0x201, 0x34), R(0x1FD, 0), W(0x1FD, 0x02), W(0x1FC, 0x02),
              R(0x202, 0x12)});
    CHECK(r.cpu.pc == 0x1234);
  }
  SUBCASE("RTS") {
    Rig r({0x60});
    r.cpu.s = 0xFB;
    r.load(0x1FC, {0x33, 0x12});
    r.expect({R(0x200, 0x60), R(0x201, 0), R(0x1FB, 0), R(0x1FC, 0x33), R(0x1FD, 0x12),
              R(0x1233, 0)});
    CHECK(r.cpu.pc == 0x1234);
  }
  SUBCASE("RTI") {
    Rig r({0x40});
    r.cpu.s = 0xFA;
    r.load(0x1FB, {0xFF, 0x34, 0x12});
    r.expect({R(0x200, 0x40), R(0x201, 0), R(0x1FA, 0), R(0x1FB, 0xFF), R(0x1FC, 0x34),
              R(0x1FD, 0x12)});
    CHECK(r.cpu.pc == 0x1234);
    CHECK(r.cpu.p == 0xEF);                     // B dropped, U set
  }
  SUBCASE("BRK") {
    Rig r({0x00, 0x77});
    r.expect({R(0x200, 0x00), R(0x201, 0x77), W(0x1FD, 0x02), W(0x1FC, 0x02), W(0x1FB, 0x34),
              R(0xFFFE, 0x00), R(0xFFFF, 0xA0)});
    CHECK(r.cpu.pc == 0xA000);
    CHECK((r.cpu.p & M6502_I) != 0);
  }
  SUBCASE("PHA and PLA") {
    Rig r({0x48, 0x68});
    r.cpu.a = 5;
    r.expect({R(0x200, 0x48), R(0x201, 0x68), W(0x1FD, 5)});
    r.expect({R(0x201, 0x68), R(0x202, 0), R(0x1FC, 0), R(0x1FD, 5)});
  }
  SUBCASE("JMP (ind) does not carry into the pointer's high byte") {
    Rig r({0x6C, 0xFF, 0x03});
    r.mem[0x3FF] = 0x34;
    r.mem[0x300] = 0x12;
    r.expect({R(0x200, 0x6C), R(0x201, 0xFF), R(0x202, 0x03), R(0x3FF, 0x34), R(0x300, 0x12)});
    CHECK(r.cpu.pc == 0x1234);
  }
  SUBCASE("SHX across a page corrupts the high address byte") {
    Rig r({0x9E, 0xF0, 0x12});
    r.cpu.x = 0x07;
    r.cpu.y = 0x20;
    r.expect({R(0x200, 0x9E), R(0x201, 0xF0), R(0x202, 0x12), R(0x1210, 0), W(0x0310, 0x03)});
  }
}

TEST_CASE("decimal mode is stored but ignored") {
  Rig r({0xF8, 0x18, 0x69, 0x01, 0x38, 0xE9, 0x01});
  r.cpu.a = 0x09;
  r.step(); r.step(); r.step();
  CHECK(r.cpu.a == 0x0A);
  r.step(); r.step();
  CHECK(r.cpu.a == 0x09);
  CHECK((r.cpu.p & M6502_D) != 0);
}

TEST_CASE("power-on and reset") {
  Rig r;
  r.cpu.jammed = 1;
  m6502_init(&r.cpu);
  CHECK(r.cpu.jammed == 0);
  CHECK(r.cpu.cycles == 0);
  CHECK(r.cpu.p == 0x24);
  CHECK(r.cpu.s == 0);
  CHECK(r.cpu.bus.ctx == &r);
  r.log.clear();
  m6502_reset(&r.cpu);
  const std::vector<Cycle> want = {R(0, 0), R(0, 0), R(0x100, 0), R(0x1FF, 0), R(0x1FE, 0),
                                   R(0xFFFC, 0x00), R(0xFFFD, 0x90)};
  CHECK(r.log == want);
  CHECK(r.cpu.cycles == 7);
  CHECK(r.cpu.s == 0xFD);
  CHECK(r.cpu.pc == 0x9000);
  CHECK((r.cpu.p & M6502_I) != 0);
}

TEST_CASE("NMI: sequence, edge detection, polling point") {
  SUBCASE("sequence") {
    Rig r({0xEA});
    r.nmi_at[1] = 1;
    r.step();
    CHECK(r.cpu.take_int == 1);
    r.expect({R(0x201, 0), R(0x201, 0), W(0x1FD, 0x02), W(0x1FC, 0x01), W(0x1FB, 0x24),
              R(0xFFFA, 0x00), R(0xFFFB, 0x80)});
    CHECK(r.cpu.pc == 0x8000);
  }
  SUBCASE("edge in the last cycle waits one more instruction") {
    Rig r({0xEA, 0xEA, 0xEA});
    r.nmi_at[2] = 1;
    CHECK(instructions_before(r, 0x8000) == 2);
  }
  SUBCASE("a line held low fires only once; a new edge fires again") {
    Rig r({0xEA});
    r.nmi_at[1] = 1;
    CHECK(instructions_before(r, 0x8000) == 1);
    for (int i = 0; i < 20; i++) r.step();
    CHECK(r.cpu.pc == 0x8014);
    r.nmi_at[r.cpu.cycles + 1] = 0;
    r.nmi_at[r.cpu.cycles + 3] = 1;
    CHECK(instructions_before(r, 0x8000) == 2);
  }
  SUBCASE("a one-cycle pulse is latched") {
    Rig r({0xAD, 0x00, 0x03});
    r.nmi_at[1] = 1;
    r.nmi_at[2] = 0;
    CHECK(instructions_before(r, 0x8000) == 1);
  }
}

TEST_CASE("IRQ: level, mask and polling point") {
  SUBCASE("masked by I") {
    Rig r;
    for (int a = 0x200; a < 0x220; a++) r.mem[(size_t)a] = 0xEA;
    r.cpu.irq_line = 1;
    CHECK(instructions_before(r, 0xA000) == -1);
  }
  SUBCASE("taken when I is clear, B pushed clear") {
    Rig r({0xEA, 0xEA});
    r.cpu.p = M6502_U;
    r.irq_at[1] = 1;
    CHECK(instructions_before(r, 0xA000) == 1);
    CHECK(pushed_p(r) == M6502_U);
    CHECK(pushed_pc(r) == 0x201);
  }
  SUBCASE("withdrawn before the poll: not taken") {
    Rig r({0xAD, 0x00, 0x03});
    for (int a = 0x203; a < 0x220; a++) r.mem[(size_t)a] = 0xEA;
    r.cpu.p = M6502_U;
    r.irq_at[1] = 1;
    r.irq_at[3] = 0;
    CHECK(instructions_before(r, 0xA000) == -1);
  }
  SUBCASE("CLI delays by one instruction") {
    Rig r({0x58, 0xEA, 0xEA});
    r.cpu.irq_line = 1;
    CHECK(instructions_before(r, 0xA000) == 2);
    CHECK(pushed_pc(r) == 0x202);
  }
  SUBCASE("SEI still lets the IRQ in, with I set in the pushed P") {
    Rig r({0x78, 0xEA});
    r.cpu.p = M6502_U;
    r.irq_at[1] = 1;
    CHECK(instructions_before(r, 0xA000) == 1);
    CHECK((pushed_p(r) & M6502_I) != 0);
  }
  SUBCASE("PLP clearing I delays by one instruction") {
    Rig r({0x28, 0xEA, 0xEA});
    r.cpu.s = 0xFC;
    r.mem[0x1FD] = 0;
    r.cpu.irq_line = 1;
    CHECK(instructions_before(r, 0xA000) == 2);
  }
  SUBCASE("PLP setting I still lets a pending IRQ in") {
    Rig r({0x28, 0xEA});
    r.cpu.s = 0xFC;
    r.mem[0x1FD] = M6502_I;
    r.cpu.p = M6502_U;
    r.irq_at[1] = 1;
    CHECK(instructions_before(r, 0xA000) == 1);
  }
  SUBCASE("RTI clearing I takes effect at once") {
    Rig r({0x40});
    r.cpu.s = 0xFA;
    r.load(0x1FB, {0x00, 0x00, 0x03});
    r.cpu.irq_line = 1;
    CHECK(instructions_before(r, 0xA000) == 1);
    CHECK(pushed_pc(r) == 0x300);
  }
  SUBCASE("RTI setting I blocks at once") {
    Rig r({0x40});
    r.cpu.s = 0xFA;
    r.load(0x1FB, {M6502_I, 0x00, 0x03});
    for (int a = 0x300; a < 0x320; a++) r.mem[(size_t)a] = 0xEA;
    r.cpu.p = M6502_U;
    r.irq_at[1] = 1;
    CHECK(instructions_before(r, 0xA000) == -1);
  }
}

TEST_CASE("branch polling quirk") {
  // cycle: in which cycle of the branch the IRQ appears. Returns how many
  // instructions (the branch included) run before the interrupt.
  auto run = [](int offset, bool taken, int cycle) {
    Rig r({0xD0, offset});
    for (int a = 0x180; a < 0x280; a++)
      if (a < 0x200 || a > 0x201) r.mem[(size_t)a] = 0xEA;
    r.cpu.p = (uint8_t)(M6502_U | (taken ? 0 : M6502_Z));
    r.irq_at[(uint64_t)cycle] = 1;
    return instructions_before(r, 0xA000);
  };
  CHECK(run(0x10, false, 1) == 1);
  CHECK(run(0x10, false, 2) == 2);
  CHECK(run(0x10, true, 1) == 1);
  CHECK(run(0x10, true, 2) == 2);   // ignored by the taken branch
  CHECK(run(0x10, true, 3) == 2);
  CHECK(run(0x80, true, 1) == 1);
  CHECK(run(0x80, true, 2) == 1);   // seen by the second poll
  CHECK(run(0x80, true, 3) == 1);
  CHECK(run(0x80, true, 4) == 2);
}

TEST_CASE("NMI hijacks BRK and IRQ") {
  for (int cycle = 1; cycle <= 7; cycle++) {
    CAPTURE(cycle);
    const bool hijack = cycle <= 4;
    {
      Rig r({0x00, 0x00});
      r.nmi_at[(uint64_t)cycle] = 1;
      CHECK(r.step() == 7);
      CHECK(r.cpu.pc == (hijack ? 0x8000 : 0xA000));
      CHECK((pushed_p(r) & M6502_B) != 0);
      r.step();                              // at least one handler instruction
      CHECK(r.cpu.pc == (hijack ? 0x8001 : 0xA001));
      if (!hijack) {
        r.step();
        CHECK(r.cpu.pc == 0x8000);
      }
    }
    {
      Rig r({0xEA});
      r.cpu.p = M6502_U;
      r.irq_at[1] = 1;
      r.nmi_at[(uint64_t)(2 + cycle)] = 1;   // the sequence starts at cycle 3
      r.step();
      CHECK(r.step() == 7);
      CHECK(r.cpu.pc == (hijack ? 0x8000 : 0xA000));
      CHECK((pushed_p(r) & M6502_B) == 0);
      r.step();
      CHECK(r.cpu.pc == (hijack ? 0x8001 : 0xA001));
      if (!hijack) {
        r.step();
        CHECK(r.cpu.pc == 0x8000);
      }
    }
  }
}

TEST_CASE("KIL jams until reset") {
  const int kil[] = {0x02, 0x12, 0x22, 0x32, 0x42, 0x52, 0x62, 0x72, 0x92, 0xB2, 0xD2, 0xF2};
  for (int code : kil) {
    CAPTURE(code);
    Rig r({code, 0x55});
    r.expect({R(0x200, (uint8_t)code), R(0x201, 0x55)});
    CHECK(r.cpu.jammed == 1);
    r.cpu.nmi_line = 1;
    r.cpu.irq_line = 1;
    r.cpu.p = M6502_U;
    for (int i = 0; i < 5; i++) CHECK(r.step() == 1);
    CHECK(r.cpu.pc == 0x201);
    CHECK(r.cpu.s == 0xFD);
    m6502_reset(&r.cpu);
    CHECK(r.cpu.jammed == 0);
    CHECK(r.cpu.pc == 0x9000);
  }
}
