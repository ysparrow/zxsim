// The downloaded test ROMs (scripts/fetch-nes-tests.sh), run in parallel.
// Every case is listed: one that cannot pass yet carries the reason, is
// reported as an expected failure, and fails the suite if it starts passing.
#include <atomic>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include "nesdebug.h"
#include "nesmachine.h"
#include "../test_util.h"

namespace {

enum class Judge {
  Blargg,       // status and text at $6000
  Screen,       // "PASSED" / "Passed" (or "$01") in the nametable
  Mapperel,     // Holy Mapperel's report: detailed result 0000, memories OK
  Hash          // framebuffer after `frames` frames, checked by eye once
};

struct RomCase {
  const char* path;
  Judge judge = Judge::Blargg;
  int frames = 6000;                       // limit (Hash: exact count)
  const char* expected_fail = nullptr;     // why it cannot pass yet
  uint64_t hash = 0;
  int press_start_at = 0;
  uint8_t buttons = NES_PAD_START;         // what press_start_at presses
  int submapper = -1;                      // >= 0: rewrite the header as NES 2.0
  const char* must_show = nullptr;         // Mapperel: a further line of the report
};

const char* const APU = "needs the APU (frame counter, DMC, IRQs): the APU is still a stub";

void mapperCases(std::vector<RomCase>& v) {
  static std::deque<std::string> keep;
  auto add = [&](const std::string& path, Judge j = Judge::Blargg, int frames = 2000) -> RomCase& {
    keep.push_back(path);
    RomCase c;
    c.path = keep.back().c_str();
    c.judge = j;
    c.frames = frames;
    v.push_back(c);
    return v.back();
  };
  // MMC3. The two revisions exclude each other: the header's submapper picks.
  const char* const REV_A = "tests the other MMC3 revision (A, NES 2.0 submapper 4); an iNES header gets B";
  for (const char* n : {"1-clocking", "2-details", "3-A12_clocking", "4-scanline_timing", "5-MMC3"}) {
    add("mmc3_test/" + std::string(n) + ".nes");
    add("mmc3_test_2/rom_singles/" + std::string(n) + ".nes");
  }
  // Despite its name mmc3_test's "6-MMC6" tests revision A; mmc3_test_2 renamed it.
  for (const char* path : {"mmc3_test/6-MMC6.nes", "mmc3_test_2/rom_singles/6-MMC3_alt.nes"}) {
    add(path).expected_fail = REV_A;
    add(path).submapper = 4;
  }
  for (const char* n : {"1.Clocking", "2.Details", "3.A12_clocking", "4.Scanline_timing", "6.MMC3_rev_B"})
    add("mmc3_irq_tests/" + std::string(n) + ".nes", Judge::Screen, 600);
  add("mmc3_irq_tests/5.MMC3_rev_A.nes", Judge::Screen, 600).expected_fail = REV_A;
  add("mmc3_irq_tests/5.MMC3_rev_A.nes", Judge::Screen, 600).submapper = 4;

  // MMC5 and MMC1. These have no verdict of their own; the pictures were
  // checked by eye: mmc5test_v2 against its source (bank digits in each mode),
  // exram draws its bars from code run in ExRAM, mmc5test splits at the line
  // 159 it asks the IRQ for, mmc1_a12 runs and shows its menu (not compared
  // with hardware).
  auto hashed = [&](const char* path, uint64_t hash, uint8_t button = 0) {
    RomCase& c = add(path, Judge::Hash, 300);
    c.hash = hash;
    c.buttons = button;
    c.press_start_at = button ? 100 : 0;
  };
  hashed("mmc5test_v2/mmc5test.nes", 0xA8C01989EF55135Cull);
  hashed("mmc5test_v2/mmc5test.nes", 0xDB79641CD6B88377ull, NES_PAD_START);       // 8x8 sprites
  hashed("mmc5test_v2/mmc5test.nes", 0x3448ABA82B769185ull, NES_PAD_SELECT);      // extended attributes
  hashed("mmc5test_v2/mmc5test.nes", 0x334E6C48BC4B79F5ull, NES_PAD_UP);          // fill mode
  hashed("mmc5test/mmc5test.nes", 0xF487D70CD2A6CE63ull);
  hashed("exram/mmc5exram.nes", 0xFFA28ADE07EBA61Bull);
  hashed("MMC1_A12/mmc1_a12.nes", 0xEF2EFCD2B30D7B44ull);

  // Holy Mapperel: every board of a supported mapper.
  auto board = [&](const char* name, const char* memory) {
    RomCase& c = add("../holy-mapperel/testroms/" + std::string(name) + ".nes", Judge::Mapperel, 1200);
    c.must_show = memory;
  };
  for (const char* n : {"M0_P32K_C8K_V", "M0_P32K_CR32K_V", "M0_P32K_CR8K_V", "M1_P128K_C128K", "M1_P128K_C32K",
                        "M1_P128K_CR8K", "M1_P128K", "M2_P128K_CR8K_V", "M2_P128K_V", "M3_P32K_C32K_H",
                        "M4_P128K_CR32K", "M4_P128K_CR8K", "M4_P128K", "M4_P256K_C256K", "M7_P128K_CR8K",
                        "M7_P128K", "M9_P128K_C64K", "M11_P64K_C64K_V", "M11_P64K_CR32K_V", "M66_P64K_C16K_V"})
    board(n, nullptr);
  for (const char* n : {"M1_P128K_C128K_S8K", "M1_P128K_C128K_W8K", "M1_P128K_C32K_S8K", "M1_P128K_C32K_W8K",
                        "M1_P512K_CR8K_S8K", "M1_P512K_S8K", "M10_P128K_C64K_S8K", "M10_P128K_C64K_W8K",
                        "M69_P128K_C64K_S8K", "M69_P128K_C64K_W8K"})
    board(n, "8K PRG RAM OK");
  for (const char* n : {"M1_P512K_CR8K_S32K", "M1_P512K_S32K"}) board(n, "32K PRG RAM OK");
}

std::vector<RomCase> cases() {
  std::vector<RomCase> v;
  auto add = [&](const std::string& dir, std::initializer_list<const char*> names, Judge j, int frames) {
    static std::deque<std::string> keep;             // paths live for the whole run
    for (const char* n : names) {
      keep.push_back(dir + n + ".nes");
      RomCase c;
      c.path = keep.back().c_str();
      c.judge = j;
      c.frames = frames;
      v.push_back(c);
    }
  };
  add("instr_test-v5/rom_singles/",
      {"01-basics", "02-implied", "04-zero_page", "05-zp_xy", "06-absolute", "07-abs_xy", "08-ind_x", "09-ind_y",
       "10-branches", "11-stack", "12-jmp_jsr", "13-rts", "14-rti", "15-brk", "16-special"},
      Judge::Blargg, 3000);
  add("instr_test-v5/", {"official_only"}, Judge::Blargg, 6000);
  add("instr_misc/rom_singles/", {"01-abs_x_wrap", "02-branch_wrap", "03-dummy_reads"}, Judge::Blargg, 2000);
  add("cpu_reset/", {"ram_after_reset", "registers"}, Judge::Blargg, 1200);
  add("cpu_exec_space/", {"test_cpu_exec_space_apu", "test_cpu_exec_space_ppuio"}, Judge::Blargg, 2000);
  add("instr_test-v5/rom_singles/", {"03-immediate"}, Judge::Blargg, 2000);
  add("instr_test-v5/", {"all_instrs"}, Judge::Blargg, 4000);
  add("cpu_interrupts_v2/rom_singles/", {"2-nmi_and_brk"}, Judge::Blargg, 2000);
  add("ppu_vbl_nmi/rom_singles/",
      {"01-vbl_basics", "02-vbl_set_time", "03-vbl_clear_time", "04-nmi_control", "05-nmi_timing", "06-suppression",
       "07-nmi_on_timing", "08-nmi_off_timing", "09-even_odd_frames", "10-even_odd_timing"},
      Judge::Blargg, 2000);
  add("ppu_vbl_nmi/", {"ppu_vbl_nmi"}, Judge::Blargg, 4000);
  add("oam_read/", {"oam_read"}, Judge::Blargg, 2000);
  add("oam_stress/", {"oam_stress"}, Judge::Blargg, 4000);
  add("ppu_open_bus/", {"ppu_open_bus"}, Judge::Blargg, 2000);
  add("ppu_read_buffer/", {"test_ppu_read_buffer"}, Judge::Blargg, 3000);
  add("cpu_dummy_writes/", {"cpu_dummy_writes_oam", "cpu_dummy_writes_ppumem"}, Judge::Blargg, 2000);

  add("cpu_dummy_reads/", {"cpu_dummy_reads"}, Judge::Screen, 1500);
  add("cpu_timing_test6/", {"cpu_timing_test"}, Judge::Screen, 1500);
  add("branch_timing_tests/", {"1.Branch_Basics", "2.Backward_Branch", "3.Forward_Branch"}, Judge::Screen, 600);
  add("vbl_nmi_timing/",
      {"1.frame_basics", "2.vbl_timing", "3.even_odd_frames", "4.vbl_clear_timing", "5.nmi_suppression",
       "6.nmi_disable", "7.nmi_timing"},
      Judge::Screen, 1500);
  add("blargg_ppu_tests_2005.09.15b/",
      {"palette_ram", "power_up_palette", "sprite_ram", "vbl_clear_time", "vram_access"}, Judge::Screen, 600);
  add("sprite_hit_tests_2005.10.05/",
      {"01.basics", "02.alignment", "03.corners", "04.flip", "05.left_clip", "06.right_edge", "07.screen_bottom",
       "08.double_height", "09.timing_basics", "10.timing_order", "11.edge_timing"},
      Judge::Screen, 900);
  add("sprite_overflow_tests/", {"1.Basics", "2.Details", "3.Timing", "4.Obscure", "5.Emulator"}, Judge::Screen, 900);

  auto hashed = [&](const char* path, int frames, uint64_t hash, int start = 0) {
    RomCase c;
    c.path = path; c.judge = Judge::Hash; c.frames = frames; c.hash = hash; c.press_start_at = start;
    v.push_back(c);
  };
  hashed("full_palette/full_palette.nes", 30, 0x4ED54DFDD44C168Full);
  hashed("full_palette/full_palette_smooth.nes", 30, 0x9BEBC9E91325B763ull);
  hashed("full_palette/flowing_palette.nes", 30, 0x1837E3C2AA99496Full);
  hashed("scanline/scanline.nes", 30, 0x738165248F0178A3ull);            // no error stars
  hashed("other/nestest.nes", 200, 0x648D56F4E6B53A3Full, 30);           // every group "OK"

  auto fails = [&](const char* path, const char* why, int frames) {
    RomCase c;
    c.path = path; c.frames = frames; c.expected_fail = why;
    v.push_back(c);
  };
  fails("instr_misc/rom_singles/04-dummy_reads_apu.nes", APU, 1500);
  fails("instr_misc/instr_misc.nes", APU, 1500);
  fails("cpu_interrupts_v2/rom_singles/1-cli_latency.nes", APU, 600);
  fails("cpu_interrupts_v2/rom_singles/3-nmi_and_irq.nes", APU, 600);
  fails("cpu_interrupts_v2/rom_singles/4-irq_and_dma.nes", APU, 600);
  fails("cpu_interrupts_v2/rom_singles/5-branch_delays_irq.nes", APU, 600);
  fails("cpu_interrupts_v2/cpu_interrupts.nes", APU, 600);
  mapperCases(v);
  return v;
}

struct Result { bool passed = false; std::string detail; };

std::string screen(const NESMachine* m) {
  std::string s;
  const uint16_t base = nes_debug_nametable(m);
  for (int row = 0; row < 30; row++) {
    for (int col = 0; col < 32; col++) {
      const uint8_t t = nes_debug_ppu_peek(m, (uint16_t)(base + row * 32 + col));
      s += (t >= 0x20 && t < 0x7F) ? (char)t : ' ';
    }
    s += '\n';
  }
  return s;
}

// Holy Mapperel's font has the letters at tiles 1-26.
std::string mapperelScreen(const NESMachine* m) {
  std::string s;
  const uint16_t base = nes_debug_nametable(m);
  for (int i = 0; i < 32 * 30; i++) {
    const uint8_t t = nes_debug_ppu_peek(m, (uint16_t)(base + i));
    s += t >= 1 && t <= 26 ? (char)('A' + t - 1) : (t >= 0x20 && t < 0x7F) ? (char)t : ' ';
    if (i % 32 == 31) s += '\n';
  }
  return s;
}

void setSubmapper(std::vector<uint8_t>& rom, int sub) {
  rom[7] = (uint8_t)((rom[7] & 0xF0) | 8);
  rom[8] = (uint8_t)(sub << 4);
  rom[9] = 0;
  rom[10] = 0x07;                                 // 8K of PRG RAM, as iNES assumes
  rom[11] = rom[5] ? 0 : 0x07;
  for (int i = 12; i < 16; i++) rom[i] = 0;
}

uint64_t fbHash(const NESMachine* m) {
  const uint16_t* fb = nes_machine_framebuffer(m);
  uint64_t h = 1469598103934665603ull;
  for (int i = 0; i < NES_SCREEN_W * NES_SCREEN_H; i++) {
    h = (h ^ (fb[i] & 0xFF)) * 1099511628211ull;
    h = (h ^ (fb[i] >> 8)) * 1099511628211ull;
  }
  return h;
}

bool has(const std::string& s, const char* w) { return s.find(w) != std::string::npos; }

Result runCase(const RomCase& c, const std::string& root) {
  Result r;
  std::vector<uint8_t> rom;
  if (!zxt::read_file(root + c.path, rom)) { r.detail = "file missing"; return r; }
  if (c.submapper >= 0) setSubmapper(rom, c.submapper);
  NESMachine* m = nes_machine_create();
  char err[200] = "";
  if (!nes_machine_load_rom(m, rom.data(), rom.size(), c.path, NES_REGION_AUTO, err, sizeof err)) {
    r.detail = err;
    nes_machine_free(m);
    return r;
  }
  int resetIn = -1;
  r.detail = "no result within the frame limit";
  for (int f = 1; f <= c.frames; f++) {
    nes_machine_set_pad(m, 0, c.press_start_at && f >= c.press_start_at && f < c.press_start_at + 5 ? c.buttons : 0);
    nes_machine_run_frame(m);
    if (c.judge == Judge::Blargg) {
      if (nes_machine_peek(m, 0x6001) != 0xDE || nes_machine_peek(m, 0x6002) != 0xB0 ||
          nes_machine_peek(m, 0x6003) != 0x61)
        continue;
      const uint8_t st = nes_machine_peek(m, 0x6000);
      if (st == 0x81) {
        if (resetIn < 0) resetIn = 10;
        else if (--resetIn == 0) { nes_machine_reset(m); resetIn = -1; }
      } else if (st < 0x80) {
        r.passed = st == 0;
        r.detail = "code " + std::to_string(st) + ": ";
        for (unsigned a = 0x6004; a < 0x6800; a++) {
          const uint8_t ch = nes_machine_peek(m, (uint16_t)a);
          if (!ch) break;
          r.detail += (char)ch;
        }
        break;
      }
    } else if (c.judge == Judge::Screen) {
      if (f % 10) continue;
      const std::string s = screen(m);
      const bool pass = has(s, "PASSED") || has(s, "Passed") || has(s, "$01 ");
      const bool fail = has(s, "FAIL") || has(s, "Fail") || (has(s, "$0") && !has(s, "$01 ")) ||
                        has(s, "Error");
      if (pass || fail) {
        r.passed = pass && !fail;
        r.detail = s;
        break;
      }
    } else if (c.judge == Judge::Mapperel) {
      if (f % 10) continue;
      const std::string s = mapperelScreen(m);
      if (!has(s, "DETAILED TEST RESULT:")) continue;
      const int mapper = std::atoi(std::strstr(c.path, "testroms/M") + 10);
      r.passed = has(s, zxt::fmt("%03d ", mapper).c_str()) && has(s, "DETAILED TEST RESULT: 0000") &&
                 (has(s, "CHR ROM OK") || has(s, "CHR RAM OK")) && (!c.must_show || has(s, c.must_show));
      r.detail = s;
      break;
    } else if (f == c.frames) {
      const uint64_t h = fbHash(m);
      r.passed = h == c.hash;
      r.detail = zxt::fmt("framebuffer hash %016llX", (unsigned long long)h);
    }
  }
  nes_machine_free(m);
  return r;
}

}  // namespace

TEST_SUITE("testroms") {
TEST_CASE("test ROMs") {
  const std::string root = zxt::source_dir() + "/testdata/nes/nes-test-roms/";
  if (!zxt::file_exists(root + "other/nestest.nes")) {
    std::printf("[SKIPPED] NES test ROMs: %s missing, run scripts/fetch-nes-tests.sh\n", root.c_str());
    return;
  }
  const std::vector<RomCase> all = cases();
  std::vector<Result> results(all.size());
  std::atomic<size_t> next{0};
  auto work = [&] {
    for (size_t i; (i = next++) < all.size();) results[i] = runCase(all[i], root);
  };
  std::vector<std::thread> pool;
  unsigned n = std::thread::hardware_concurrency();
  for (unsigned i = 1; i < (n ? n : 4); i++) pool.emplace_back(work);
  work();
  for (auto& t : pool) t.join();

  int passed = 0, expected = 0;
  for (size_t i = 0; i < all.size(); i++) {
    const RomCase& c = all[i];
    const Result& r = results[i];
    if (c.expected_fail) {
      INFO(c.path << " now passes: remove it from the expected failures");
      CHECK_FALSE(r.passed);
      CHECK(r.detail != "file missing");
      std::printf("[EXPECTED FAIL] %s: %s\n", c.path, c.expected_fail);
      expected++;
    } else {
      INFO(c.path << ": " << r.detail);
      CHECK(r.passed);
      if (!r.passed) std::printf("[FAIL] %s (submapper %d): %s\n", c.path, c.submapper, r.detail.c_str());
      passed += r.passed;
    }
  }
  std::printf("NES test ROMs: %d passed, %d expected failures, %zu listed\n", passed, expected, all.size());
}
}
