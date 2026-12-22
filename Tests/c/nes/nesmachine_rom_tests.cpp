// The downloaded test ROMs (scripts/fetch-nes-tests.sh), run in parallel.
// Every case is listed: one that cannot pass yet carries the reason, is
// reported as an expected failure, and fails the suite if it starts passing.
#include <algorithm>
#include <atomic>
#include <cmath>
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
  Hash,         // framebuffer after `frames` frames, checked by eye once
  Crc,          // the ROM prints a checksum; its source lists the acceptable ones
  Sound,        // hash of the audio: judged by ear only, so this is a regression check
  Mixer         // apu_mixer: between the two beeps the DMC cancels the channel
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
  NESRegion region = NES_REGION_AUTO;
  std::vector<const char*> accepted;       // Crc
  int quiet = 0;                           // Mixer: largest RMS (of 32767) between the beeps
};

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

  add("instr_misc/rom_singles/", {"04-dummy_reads_apu"}, Judge::Blargg, 1500);
  add("instr_misc/", {"instr_misc"}, Judge::Blargg, 3000);
  add("cpu_interrupts_v2/rom_singles/",
      {"1-cli_latency", "3-nmi_and_irq", "4-irq_and_dma", "5-branch_delays_irq"}, Judge::Blargg, 2000);
  add("cpu_interrupts_v2/", {"cpu_interrupts"}, Judge::Blargg, 4000);

  // APU
  add("apu_test/rom_singles/",
      {"1-len_ctr", "2-len_table", "3-irq_flag", "4-jitter", "5-len_timing", "6-irq_flag_timing", "7-dmc_basics",
       "8-dmc_rates"},
      Judge::Blargg, 2000);
  add("apu_test/", {"apu_test"}, Judge::Blargg, 4000);
  add("apu_reset/",
      {"4015_cleared", "4017_timing", "4017_written", "irq_flag_cleared", "len_ctrs_enabled", "works_immediately"},
      Judge::Blargg, 2000);
  add("blargg_apu_2005.07.30/",
      {"01.len_ctr", "02.len_table", "03.irq_flag", "04.clock_jitter", "05.len_timing_mode0", "06.len_timing_mode1",
       "07.irq_flag_timing", "08.irq_timing", "09.reset_timing", "10.len_halt_timing", "11.len_reload_timing"},
      Judge::Screen, 600);
  const size_t pal = v.size();
  add("pal_apu_tests/",
      {"01.len_ctr", "02.len_table", "03.irq_flag", "04.clock_jitter", "05.len_timing_mode0", "06.len_timing_mode1",
       "07.irq_flag_timing", "08.irq_timing", "10.len_halt_timing", "11.len_reload_timing"},
      Judge::Screen, 600);
  for (size_t i = pal; i < v.size(); i++) v[i].region = NES_REGION_PAL;

  // DMA
  add("sprdma_and_dmc_dma/", {"sprdma_and_dmc_dma", "sprdma_and_dmc_dma_512"}, Judge::Blargg, 3000);
  add("dmc_dma_during_read4/", {"dma_2007_write", "dma_4016_read", "read_write_2007"}, Judge::Screen, 600);
  auto crc = [&](const char* path, std::vector<const char*> accepted) {
    RomCase c;
    c.path = path; c.judge = Judge::Crc; c.frames = 600; c.accepted = std::move(accepted);
    v.push_back(c);
  };
  crc("dmc_dma_during_read4/dma_2007_read.nes", {"159A7A8F", "5E3DF9C4"});
  crc("dmc_dma_during_read4/double_2007_read.nes", {"85CFD627", "F018C287", "440EF923", "E52F41A5"});
  v.back().expected_fail =
      "PPU, not DMA: two $2007 reads on consecutive cycles (LDA $20F7,X) both advance the address";

  // Listening tests.
  auto sound = [&](const char* path, uint64_t hash) {
    RomCase c;
    c.path = path; c.judge = Judge::Sound; c.frames = 120; c.hash = hash;
    v.push_back(c);
  };
  sound("dmc_tests/buffer_retained.nes", 0x9F85A88F7EC3B573ull);
  sound("dmc_tests/latency.nes", 0x4BB0A381154CFBD6ull);
  sound("dmc_tests/status.nes", 0x5230323A721BE3DDull);
  sound("dmc_tests/status_irq.nes", 0x651109C078A1017Cull);
  auto mixer = [&](const char* path, int frames, int quiet) {
    RomCase c;
    c.path = path; c.judge = Judge::Mixer; c.frames = frames; c.quiet = quiet;
    v.push_back(c);
  };
  mixer("apu_mixer/square.nes", 1080, 300);
  mixer("apu_mixer/triangle.nes", 780, 300);
  mixer("apu_mixer/dmc.nes", 780, 300);
  mixer("apu_mixer/noise.nes", 1260, 1400);                // noise fades in and out by design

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

// The beeps that frame a mixer test are far louder than what may remain between
// them. Looks at the RMS of 100 ms windows: beep, test, beep.
Result judgeMixer(const std::vector<float>& audio, int quiet) {
  std::vector<int> rms;
  for (size_t i = 0; i + 4800 <= audio.size(); i += 4800) {
    double mean = 0, sq = 0;
    for (size_t k = i; k < i + 4800; k++) mean += audio[k];
    mean /= 4800;
    for (size_t k = i; k < i + 4800; k++) sq += (audio[k] - mean) * (audio[k] - mean);
    rms.push_back((int)(std::sqrt(sq / 4800) * 32767));
  }
  std::vector<std::pair<size_t, size_t>> beeps;            // [first, last] windows
  for (size_t i = 1; i < rms.size(); i++) {
    if (rms[i] < 3000) continue;
    if (!beeps.empty() && i <= beeps.back().second + 2) beeps.back().second = i;
    else beeps.push_back({i, i});
  }
  Result r;
  if (beeps.size() != 2) { r.detail = zxt::fmt("%d beeps, expected 2", (int)beeps.size()); return r; }
  int worst = 0, sounding = 0;
  for (size_t i = beeps[0].second + 3; i + 2 < beeps[1].first; i++) {
    worst = std::max(worst, rms[i]);
    sounding += rms[i] > 0;
  }
  r.passed = worst <= quiet && sounding > 20;
  r.detail = zxt::fmt("loudest window between the beeps %d (limit %d), %d windows not silent", worst, quiet, sounding);
  return r;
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
  if (!nes_machine_load_rom(m, rom.data(), rom.size(), c.path, c.region, err, sizeof err)) {
    r.detail = err;
    nes_machine_free(m);
    return r;
  }
  int resetIn = -1;
  std::vector<float> audio;
  r.detail = "no result within the frame limit";
  for (int f = 1; f <= c.frames; f++) {
    nes_machine_set_pad(m, 0, c.press_start_at && f >= c.press_start_at && f < c.press_start_at + 5 ? c.buttons : 0);
    nes_machine_run_frame(m);
    float buf[2048];
    for (size_t n; (n = nes_machine_audio_read(m, buf, 2048)) > 0;)
      if (c.judge == Judge::Sound || c.judge == Judge::Mixer) audio.insert(audio.end(), buf, buf + n);
    if (c.judge == Judge::Mixer) {
      if (f == c.frames) r = judgeMixer(audio, c.quiet);
    } else if (c.judge == Judge::Sound) {
      if (f != c.frames) continue;
      uint64_t h = 1469598103934665603ull;
      bool sounds = false;
      for (float x : audio) {
        const uint16_t u = (uint16_t)(int16_t)(x * 32767.0f);
        h = (h ^ (u & 0xFF)) * 1099511628211ull;
        h = (h ^ (u >> 8)) * 1099511628211ull;
        sounds |= u != 0;
      }
      r.passed = sounds && h == c.hash;
      r.detail = zxt::fmt("audio hash %016llX", (unsigned long long)h);
    } else if (c.judge == Judge::Crc) {
      if (f % 10) continue;
      const std::string s = screen(m);
      r.detail = s;
      for (const char* a : c.accepted)
        if (has(s, a)) r.passed = true;
      if (r.passed) break;
    } else if (c.judge == Judge::Blargg) {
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
      const size_t code = s.find("$0");       // a result code other than 1, fully drawn
      const bool other = code != std::string::npos && code + 2 < s.size() && s[code + 2] != ' ' && s[code + 2] != '1';
      const bool fail = has(s, "FAIL") || has(s, "Fail") || other || has(s, "Error");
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

template <class F>
void parallel(size_t count, F job) {
  std::atomic<size_t> next{0};
  auto work = [&] {
    for (size_t i; (i = next++) < count;) job(i);
  };
  std::vector<std::thread> pool;
  unsigned n = std::thread::hardware_concurrency();
  for (unsigned i = 1; i < (n ? n : 4); i++) pool.emplace_back(work);
  work();
  for (auto& t : pool) t.join();
}

// AccuracyCoin draws with its own tiles: 0-9 digits, then A-Z.
std::string coinScreen(const NESMachine* m) {
  std::string s;
  const uint16_t base = nes_debug_nametable(m);
  for (int row = 0; row < 30; row++) {
    for (int col = 0; col < 32; col++) {
      const uint8_t t = (uint8_t)(nes_debug_ppu_peek(m, (uint16_t)(base + row * 32 + col)) & 0x7F);
      s += t < 10 ? (char)('0' + t) : t < 36 ? (char)('A' + t - 10) : ' ';
    }
    s += '\n';
  }
  return s;
}

struct CoinPage { int passed = 0, total = 0; bool finished = false; std::string failed; };

// Runs one menu page of AccuracyCoin: RIGHT to reach it, A to run its tests.
CoinPage coinPage(const std::vector<uint8_t>& rom, int page) {
  CoinPage r;
  NESMachine* m = nes_machine_create();
  char err[200] = "";
  if (!nes_machine_load_rom(m, rom.data(), rom.size(), "AccuracyCoin.nes", NES_REGION_NTSC, err, sizeof err)) {
    nes_machine_free(m);
    return r;
  }
  int f = 0;
  auto run = [&](int frames, uint8_t pad) {
    nes_machine_set_pad(m, 0, pad);
    while (frames--) { nes_machine_run_frame(m); f++; }
  };
  run(60, 0);
  for (int i = 0; i < page; i++) { run(5, NES_PAD_RIGHT); run(10, 0); }
  auto lines = [&] {
    r.passed = r.total = 0;
    r.failed.clear();
    int pending = 0;
    const std::string s = coinScreen(m);
    for (size_t at = 0; at < s.size(); at += 33) {
      const std::string line = s.substr(at, 32);
      const std::string word = line.substr(1, 4);
      std::string name = line.substr(8);
      while (!name.empty() && name.back() == ' ') name.pop_back();
      if (word == "PASS") { r.passed++; r.total++; }
      else if (word == "FAIL") { r.total++; r.failed += "\n    " + name + " (code " + line.substr(6, 1) + ")"; }
      else if (word == "TEST") { pending++; r.total++; r.failed += "\n    " + name + " (not finished)"; }
    }
    return pending == 0 && s.find("PAGE") != std::string::npos;
  };
  run(5, NES_PAD_A);
  run(30, 0);
  while (f < 4000 && !(r.finished = lines())) run(30, 0);
  nes_machine_free(m);
  return r;
}

}  // namespace

TEST_SUITE("testroms") {
TEST_CASE("AccuracyCoin") {
  const std::string path = zxt::source_dir() + "/testdata/nes/accuracycoin/AccuracyCoin.nes";
  std::vector<uint8_t> rom;
  if (!zxt::read_file(path, rom)) {
    std::printf("[SKIPPED] AccuracyCoin: %s missing, run scripts/fetch-nes-tests.sh\n", path.c_str());
    return;
  }
  constexpr int pages = 22;
  std::vector<CoinPage> r(pages);
  parallel(pages, [&](size_t i) { r[i] = coinPage(rom, (int)i); });
  int passed = 0, total = 0;
  for (int i = 0; i < pages; i++) {
    CHECK_MESSAGE(r[i].finished, "page " << i + 1 << " did not finish");
    std::printf("AccuracyCoin page %2d: %d/%d%s%s\n", i + 1, r[i].passed, r[i].total,
                r[i].finished ? "" : " (did not finish)", r[i].failed.c_str());
    passed += r[i].passed;
    total += r[i].total;
  }
  std::printf("AccuracyCoin: %d of %d listed tests passed\n", passed, total);
  // All APU and DMA tests pass. What fails: the unstable stores under DMA (CPU
  // core) and finer points of the PPU. Raise the floor when they are fixed.
  CHECK(passed >= 128);
}

TEST_CASE("test ROMs") {
  const std::string root = zxt::source_dir() + "/testdata/nes/nes-test-roms/";
  if (!zxt::file_exists(root + "other/nestest.nes")) {
    std::printf("[SKIPPED] NES test ROMs: %s missing, run scripts/fetch-nes-tests.sh\n", root.c_str());
    return;
  }
  const std::vector<RomCase> all = cases();
  std::vector<Result> results(all.size());
  parallel(all.size(), [&](size_t i) { results[i] = runCase(all[i], root); });

  int passed = 0, expected = 0;
  for (size_t i = 0; i < all.size(); i++) {
    const RomCase& c = all[i];
    const Result& r = results[i];
    if (c.expected_fail) {
      INFO(std::string(c.path) << " now passes: remove it from the expected failures");
      CHECK_FALSE(r.passed);
      CHECK(r.detail != "file missing");
      std::printf("[EXPECTED FAIL] %s: %s\n", c.path, c.expected_fail);
      expected++;
    } else {
      INFO(std::string(c.path) << ": " << r.detail);
      CHECK(r.passed);
      if (!r.passed) std::printf("[FAIL] %s (submapper %d): %s\n", c.path, c.submapper, r.detail.c_str());
      passed += r.passed;
    }
  }
  std::printf("NES test ROMs: %d passed, %d expected failures, %zu listed\n", passed, expected, all.size());
}
}
