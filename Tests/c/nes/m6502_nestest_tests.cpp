// nestest in automation mode ($C000), compared line by line with nestest.log.
// Needs testdata/nes (scripts/fetch-nes-tests.sh); skips without it.
#include <cstring>
#include <sstream>
#include "m6502.h"
#include "../test_util.h"

namespace {

// Just enough NROM: 2K RAM, PRG RAM, 16K PRG mirrored; I/O reads as $FF.
struct Nrom {
  uint8_t ram[0x800] = {0};
  uint8_t prg_ram[0x2000] = {0};
  std::vector<uint8_t> prg;
};

uint8_t nrom_read(void* ctx, uint16_t a) {
  Nrom* n = static_cast<Nrom*>(ctx);
  if (a < 0x2000) return n->ram[a & 0x7FF];
  if (a >= 0x8000) return n->prg[(size_t)(a - 0x8000) % n->prg.size()];
  if (a >= 0x6000) return n->prg_ram[a - 0x6000];
  return 0xFF;
}
void nrom_write(void* ctx, uint16_t a, uint8_t v) {
  Nrom* n = static_cast<Nrom*>(ctx);
  if (a < 0x2000) n->ram[a & 0x7FF] = v;
  else if (a >= 0x6000 && a < 0x8000) n->prg_ram[a - 0x6000] = v;
}

unsigned long field(const std::string& line, const char* tag, int base) {
  size_t p = line.rfind(tag);
  REQUIRE(p != std::string::npos);
  return std::stoul(line.substr(p + std::strlen(tag)), nullptr, base);
}

}  // namespace

TEST_SUITE("nestest") {
TEST_CASE("nestest matches nestest.log") {
  const std::string dir = zxt::source_dir() + "/testdata/nes/nes-test-roms/other/";
  std::vector<uint8_t> rom;
  std::string log;
  if (!zxt::read_file(dir + "nestest.nes", rom) || !zxt::read_text(dir + "nestest.log", log)) {
    std::printf("[SKIPPED] nestest: %s missing, run scripts/fetch-nes-tests.sh\n", dir.c_str());
    return;
  }
  REQUIRE(rom.size() >= 16 + 0x4000);
  Nrom n;
  n.prg.assign(rom.begin() + 16, rom.begin() + 16 + 0x4000);

  M6502 c{};
  c.bus = {&n, nrom_read, nrom_write};
  m6502_init(&c);
  m6502_reset(&c);
  c.pc = 0xC000;

  std::istringstream is(log);
  std::string line;
  int lines = 0;
  while (std::getline(is, line)) {
    if (line.size() < 4) continue;
    lines++;
    const std::string got = zxt::fmt("%04X A:%02X X:%02X Y:%02X P:%02X SP:%02X CYC:%llu", c.pc, c.a, c.x, c.y,
                                     c.p, c.s, (unsigned long long)c.cycles);
    const std::string want = zxt::fmt(
        "%04lX A:%02lX X:%02lX Y:%02lX P:%02lX SP:%02lX CYC:%lu", std::stoul(line.substr(0, 4), nullptr, 16),
        field(line, " A:", 16), field(line, " X:", 16), field(line, " Y:", 16), field(line, " P:", 16),
        field(line, " SP:", 16), field(line, "CYC:", 10));
    INFO("line " << lines << ": " << line);
    REQUIRE(got == want);
    m6502_step(&c);
  }
  CHECK(lines == 8991);
  CHECK(n.ram[2] == 0);      // the ROM's own result codes
  CHECK(n.ram[3] == 0);
  std::printf("nestest: %d log lines matched\n", lines);
}
}
