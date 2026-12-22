// APU tests: the unit driven directly, and DMA cycle counts through the machine.
#include <cmath>
#include <map>
#include <memory>
#include <vector>
#include "nes_rom_builder.h"
#include "../test_util.h"
extern "C" {
#include "../../../Sources/NESMachine/nes_internal.h"
}

namespace {

struct Apu {
  std::unique_ptr<NESApu> a{new NESApu};
  std::vector<float> out;
  explicit Apu(NESRegion r = NES_REGION_NTSC, int rate = 48000) { nes_apu_init(a.get(), r, rate); }
  void write(uint16_t addr, uint8_t v) { nes_apu_write(a.get(), addr, v); }
  uint8_t status() const { return nes_apu_peek_status(a.get()); }
  void drain() {
    float buf[1024];
    for (size_t n; (n = nes_apu_read(a.get(), buf, 1024)) > 0;) out.insert(out.end(), buf, buf + n);
  }
  void run(uint64_t cycles) {
    for (uint64_t i = 0; i < cycles; i++) {
      nes_apu_clock(a.get());
      if ((i & 0xFFFF) == 0) drain();
    }
    drain();
  }
  double seconds(double s) const { return s * a->cpu_hz_num / a->cpu_hz_den; }
};

// Rising zero crossings per second, with hysteresis.
double frequency(const std::vector<float>& s, int rate) {
  int count = 0;
  size_t first = 0, last = 0;
  bool low = false;
  for (size_t i = (size_t)rate / 4; i < s.size(); i++) {
    if (s[i] < -0.02f) low = true;
    else if (s[i] > 0.02f && low) {
      low = false;
      if (!count) first = i;
      last = i;
      count++;
    }
  }
  return count > 1 ? (count - 1) * (double)rate / (double)(last - first) : 0;
}

}  // namespace

TEST_CASE("silence is exactly silent") {
  for (NESRegion r : {NES_REGION_NTSC, NES_REGION_PAL, NES_REGION_DENDY}) {
    Apu apu(r);
    apu.run(1000000);
    REQUIRE(!apu.out.empty());
    size_t loud = 0;
    for (float v : apu.out) loud += v != 0.0f;
    CHECK(loud == 0);
  }
}

TEST_CASE("the number of samples follows the CPU clock exactly") {
  for (NESRegion r : {NES_REGION_NTSC, NES_REGION_PAL, NES_REGION_DENDY})
    for (int rate : {8000, 44100, 48000, 96000, 192000}) {
      Apu apu(r, rate);
      const uint64_t cycles = 1000003;
      apu.run(cycles);
      CHECK(apu.out.size() == cycles * (uint64_t)rate * apu.a->cpu_hz_den / apu.a->cpu_hz_num);
    }
}

TEST_CASE("a reader that falls behind loses the oldest samples") {
  Apu apu;
  for (int i = 0; i < 2000000; i++) nes_apu_clock(apu.a.get());
  CHECK(apu.a->pending == NES_APU_MAX_PENDING);
}

TEST_CASE("pulse and triangle frequencies") {
  for (NESRegion r : {NES_REGION_NTSC, NES_REGION_PAL, NES_REGION_DENDY}) {
    for (int channel = 0; channel < 3; channel++) {
      Apu apu(r);
      const int t = 253;
      apu.write(0x4015, 0x07);
      if (channel < 2) {
        const uint16_t base = (uint16_t)(0x4000 + channel * 4);
        apu.write(base, 0xBF);                          // 50%, halt, constant 15
        apu.write((uint16_t)(base + 2), t);
        apu.write((uint16_t)(base + 3), 0);
      } else {
        apu.write(0x4008, 0xFF);
        apu.write(0x400A, t);
        apu.write(0x400B, 0);
      }
      apu.run((uint64_t)apu.seconds(1.25));
      const double cpu = (double)apu.a->cpu_hz_num / apu.a->cpu_hz_den;
      const double want = cpu / ((channel < 2 ? 16 : 32) * (t + 1));
      CHECK(frequency(apu.out, 48000) == doctest::Approx(want).epsilon(0.002));
    }
  }
}

TEST_CASE("length counters count half frames unless halted") {
  Apu apu;
  apu.write(0x4015, 0x0F);
  apu.write(0x4000, 0x10);
  apu.write(0x4003, 3 << 3);                    // length 2
  apu.write(0x400C, 0x30);                      // halted
  apu.write(0x400F, 3 << 3);
  apu.run(14000);
  CHECK((apu.status() & 0x09) == 0x09);
  apu.run(40000);                               // both half frames
  CHECK((apu.status() & 0x09) == 0x08);
  apu.write(0x4015, 0x07);
  CHECK((apu.status() & 0x08) == 0);
}

TEST_CASE("the envelope decays once per quarter frame and loops when asked") {
  for (int loop = 0; loop < 2; loop++) {
    Apu apu;
    apu.write(0x4015, 0x01);
    apu.write(0x4000, (uint8_t)(loop ? 0x20 : 0));      // period 0: one step a quarter frame
    apu.write(0x4003, 0x08);
    apu.run(7460);
    CHECK(apu.a->pulse[0].env.decay == 15);             // the start
    apu.run(7457);
    CHECK(apu.a->pulse[0].env.decay == 14);
    apu.run(29830 * 4 - 7457);                          // 16 quarter frames after the start
    CHECK(apu.a->pulse[0].env.decay == (loop ? 15 : 0));
  }
}

TEST_CASE("sweep: ones' and two's complement, muting") {
  for (int i = 0; i < 2; i++) {
    Apu apu;
    const uint16_t base = (uint16_t)(0x4000 + i * 4);
    apu.write(0x4015, 0x03);
    apu.write(base, 0x3F);
    apu.write((uint16_t)(base + 1), 0x89);              // enabled, period 0, negate, shift 1
    apu.write((uint16_t)(base + 2), 0x00);
    apu.write((uint16_t)(base + 3), 0x01);              // period $100
    apu.run(15000);                                     // one half frame
    CHECK(apu.a->pulse[i].period == (i == 0 ? 0x7F : 0x80));
    apu.run(29830 * 8);                                 // stops below 8, where the channel mutes
    CHECK(apu.a->pulse[i].period < 8);
  }
  Apu apu;                                              // a target above $7FF leaves the period alone
  apu.write(0x4015, 0x01);
  apu.write(0x4000, 0xBF);
  apu.write(0x4001, 0x81);
  apu.write(0x4002, 0x00);
  apu.write(0x4003, 0x06);
  apu.run(48000);
  CHECK(apu.a->pulse[0].period == 0x600);
  size_t loud = 0;
  for (size_t i = 100; i < apu.out.size(); i++) loud += std::fabs(apu.out[i]) > 0.01f;
  CHECK(loud == 0);
}

TEST_CASE("noise skipped while silent is where it would have been") {
  for (int mode = 0; mode < 2; mode++)
    for (int period : {0, 1, 5, 15}) {
      Apu silent, heard;
      for (Apu* a : {&silent, &heard}) {
        a->write(0x4015, 0x08);
        a->write(0x400C, (uint8_t)(a == &heard ? 0x3F : 0x30));
        a->write(0x400E, (uint8_t)((mode << 7) | period));
        a->write(0x400F, 0x08);
        a->run(100001);
        a->write(0x400C, 0x3F);                          // catches up
      }
      CHECK(silent.a->noise.lfsr == heard.a->noise.lfsr);
      CHECK(silent.a->noise.next == heard.a->noise.next);
    }
}

TEST_CASE("DMC DMA: a load steals 3 cycles, a reload 4") {
  nesrom::Rom rom;
  rom.lda_sta(0x4F, 0x4010);                    // loop, fastest rate
  rom.lda_sta(0x00, 0x4012);
  rom.lda_sta(0x01, 0x4013);                    // 17 bytes
  rom.lda_sta(0x10, 0x4015);
  const uint16_t nops = rom.here();
  for (int i = 0; i < 2000; i++) rom.code({0xEA});
  rom.jmpSelf();
  const std::vector<uint8_t> image = rom.image();
  NESMachine* m = nes_machine_create();
  REQUIRE(nes_machine_load_rom(m, image.data(), image.size(), "d.nes", NES_REGION_NTSC, nullptr, 0) == 1);
  while (m->cpu.pc != nops) nes_machine_step(m);
  std::map<uint64_t, int> lengths;
  for (int i = 0; i < 1900; i++) {
    const uint64_t before = nes_machine_cycles(m);
    nes_machine_step(m);
    lengths[nes_machine_cycles(m) - before]++;
  }
  nes_machine_free(m);
  CHECK(lengths[5] == 1);                       // the load
  CHECK(lengths[6] >= 8);                       // reloads, every 432 cycles
  CHECK(lengths[2] + lengths[5] + lengths[6] == 1900);
}

TEST_CASE("DMC DMA during OAM DMA costs at most 3 cycles more") {
  nesrom::Rom rom;
  rom.lda_sta(0x4F, 0x4010);
  rom.lda_sta(0xFF, 0x4013);
  rom.lda_sta(0x10, 0x4015);
  const uint16_t loop = rom.here();
  rom.code({0xA9, 0x02, 0x8D, 0x14, 0x40, 0x4C, loop & 0xFF, loop >> 8});
  const std::vector<uint8_t> image = rom.image();
  NESMachine* m = nes_machine_create();
  REQUIRE(nes_machine_load_rom(m, image.data(), image.size(), "o.nes", NES_REGION_NTSC, nullptr, 0) == 1);
  while (m->cpu.pc != loop) nes_machine_step(m);
  std::map<uint64_t, int> extra;
  for (int i = 0; i < 300; i++) {
    nes_machine_step(m);                        // LDA
    nes_machine_step(m);                        // STA
    const uint64_t before = nes_machine_cycles(m);
    nes_machine_step(m);                        // JMP, preceded by the DMA
    extra[nes_machine_cycles(m) - before - 3]++;
  }
  nes_machine_free(m);
  int plain = 0, stolen = 0;
  for (const auto& e : extra) {
    if (!e.second) continue;
    CHECK(e.first >= 513);
    CHECK(e.first <= 514 + 2 * 2);              // 4-5 reloads fit no OAM DMA: at most two
    (e.first <= 514 ? plain : stolen) += e.second;
  }
  CHECK(plain > 0);
  CHECK(stolen > 0);
}
