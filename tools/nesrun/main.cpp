// nesrun: headless NES runner for verification (screenshots, text, test ROMs).
// Built by SwiftPM and CMake from this one file. See docs/NESRUN.md.
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include "nesdebug.h"
#include "nesmachine.h"
#include "m6502.h"
#include "testroms.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <chrono>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

static const char* const USAGE =
    "usage: nesrun [options] FILE(.nes|.zip)\n"
    "  --load FILE           same as the positional file\n"
    "  --region R            auto (default), ntsc, pal, dendy\n"
    "  --frames N            frames to run (default 60; with --test 3600)\n"
    "  --shot F:FILE.png     write a screenshot after frame F (counted from 1)\n"
    "  --shot-every N:PREFIX write PREFIX-<frame>.png every N frames\n"
    "  --wav FILE            write the audio as 16-bit mono 48 kHz WAV\n"
    "  --pad F:BUTTONS[:HOLD]  press on pad 1 from frame F for HOLD frames (default 5)\n"
    "  --pad2 F:BUTTONS[:HOLD] the same for pad 2; buttons: A B SELECT START UP DOWN LEFT RIGHT, joined by +\n"
    "  --info                print the cartridge details\n"
    "  --reset-at F          press reset before frame F\n"
    "  --peek ADDR[:N]       print N bytes of CPU memory at the end (hex address)\n"
    "  --text F|end          print the nametable as ASCII after frame F / at the end\n"
    "  --hash F|end          print a hash of the framebuffer\n"
    "  --trace N             print the first N instructions\n"
    "  --test                blargg test protocol at $6000; exit code 0 on pass\n"
    "  --load-state FILE     restore a .nesstate after loading (it sets the region)\n"
    "  --save-state [F:]FILE save a .nesstate after frame F, or at the end\n"
    "  --sav FILE            battery RAM: read if the file exists, written at the end\n"
    "  --speed               print the emulation speed\n"
    "  --make-test-rom mapperN FILE  write a built-in test image for mapper N and exit\n";

struct PadEvent { int port, frame, hold; uint8_t buttons; };

static FILE* openFile(const std::string& path, const char* mode) {
#ifdef _WIN32
  wchar_t wp[4096], wm[8];
  if (!MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wp, 4096) ||
      !MultiByteToWideChar(CP_UTF8, 0, mode, -1, wm, 8))
    return nullptr;
  return _wfopen(wp, wm);
#else
  return std::fopen(path.c_str(), mode);
#endif
}

static bool readFile(const std::string& path, std::vector<uint8_t>& out) {
  FILE* f = openFile(path, "rb");
  if (!f) return false;
  out.clear();
  uint8_t buf[65536];
  size_t n;
  while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) {
    out.insert(out.end(), buf, buf + n);
    if (out.size() > (128u << 20)) break;
  }
  std::fclose(f);
  return true;
}

static bool writeFile(const std::string& path, const void* data, size_t len) {
  FILE* f = openFile(path, "wb");
  if (!f) return false;
  bool ok = std::fwrite(data, 1, len, f) == len;
  ok = std::fclose(f) == 0 && ok;
  return ok;
}

static void pngSink(void* ctx, void* data, int size) {
  auto* v = static_cast<std::vector<uint8_t>*>(ctx);
  const auto* p = static_cast<const uint8_t*>(data);
  v->insert(v->end(), p, p + size);
}

static std::vector<uint8_t> pngData(const NESMachine* m) {
  static float pal[NES_PALETTE_SIZE * 3];
  nes_palette_rgb(nes_machine_region(m), pal);
  const uint16_t* fb = nes_machine_framebuffer(m);
  std::vector<uint8_t> px((size_t)NES_SCREEN_W * NES_SCREEN_H * 3);
  for (int i = 0; i < NES_SCREEN_W * NES_SCREEN_H; i++)
    for (int c = 0; c < 3; c++)
      px[(size_t)i * 3 + c] = (uint8_t)(pal[(fb[i] & NES_PIXEL_MASK) * 3 + c] * 255.0f + 0.5f);
  std::vector<uint8_t> out;
  stbi_write_png_to_func(pngSink, &out, NES_SCREEN_W, NES_SCREEN_H, 3, px.data(), NES_SCREEN_W * 3);
  return out;
}

static void shot(const NESMachine* m, const std::string& path) {
  std::vector<uint8_t> d = pngData(m);
  if (d.empty() || !writeFile(path, d.data(), d.size())) std::fprintf(stderr, "cannot write %s\n", path.c_str());
}

static std::string screenText(const NESMachine* m) {
  const uint16_t base = nes_debug_nametable(m);
  std::string all;
  for (int row = 0; row < 30; row++) {
    std::string line;
    for (int col = 0; col < 32; col++) {
      uint8_t t = nes_debug_ppu_peek(m, (uint16_t)(base + row * 32 + col));
      line += (t >= 0x20 && t < 0x7F) ? (char)t : ' ';
    }
    while (!line.empty() && line.back() == ' ') line.pop_back();
    if (!line.empty()) all += line + "\n";
  }
  return all;
}

static uint64_t fbHash(const NESMachine* m) {
  const uint16_t* fb = nes_machine_framebuffer(m);
  uint64_t h = 1469598103934665603ull;
  for (int i = 0; i < NES_SCREEN_W * NES_SCREEN_H; i++) {
    h = (h ^ (fb[i] & 0xFF)) * 1099511628211ull;
    h = (h ^ (fb[i] >> 8)) * 1099511628211ull;
  }
  return h;
}

static uint8_t parseButtons(const std::string& s, bool& ok) {
  static const struct { const char* n; uint8_t b; } names[] = {
      {"A", NES_PAD_A},       {"B", NES_PAD_B},       {"SELECT", NES_PAD_SELECT}, {"START", NES_PAD_START},
      {"UP", NES_PAD_UP},     {"DOWN", NES_PAD_DOWN}, {"LEFT", NES_PAD_LEFT},     {"RIGHT", NES_PAD_RIGHT}};
  uint8_t v = 0;
  size_t a = 0;
  while (a <= s.size()) {
    size_t b = s.find('+', a);
    if (b == std::string::npos) b = s.size();
    std::string w = s.substr(a, b - a);
    for (char& c : w)
      if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    bool found = false;
    for (const auto& n : names)
      if (w == n.n) { v |= n.b; found = true; }
    if (!found) ok = false;
    a = b + 1;
  }
  return v;
}

static void writeWav(const std::string& path, const std::vector<int16_t>& s, uint32_t rate) {
  std::vector<uint8_t> w;
  auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; i++) w.push_back((uint8_t)(v >> (8 * i))); };
  auto u16 = [&](uint32_t v) { w.push_back((uint8_t)v); w.push_back((uint8_t)(v >> 8)); };
  auto tag = [&](const char* t) { w.insert(w.end(), t, t + 4); };
  const uint32_t bytes = (uint32_t)s.size() * 2;
  tag("RIFF"); u32(36 + bytes); tag("WAVE"); tag("fmt "); u32(16); u16(1); u16(1); u32(rate); u32(rate * 2);
  u16(2); u16(16); tag("data"); u32(bytes);
  for (int16_t v : s) u16((uint16_t)v);
  if (!writeFile(path, w.data(), w.size())) std::fprintf(stderr, "cannot write %s\n", path.c_str());
}

static const char* regionName(NESRegion r) {
  return r == NES_REGION_PAL ? "PAL" : r == NES_REGION_DENDY ? "Dendy" : r == NES_REGION_NTSC ? "NTSC" : "auto";
}

static bool saveStateFile(NESMachine* m, const std::string& path) {
  std::vector<uint8_t> png = pngData(m);
  NESStateMeta meta{};
  meta.created = (uint64_t)std::time(nullptr);
  meta.thumb = png.data();
  meta.thumb_len = png.size();
  meta.thumb_format = NES_THUMB_PNG;
  const size_t need = nes_machine_save_state(m, &meta, nullptr, 0);
  std::vector<uint8_t> d(need);
  if (!need || nes_machine_save_state(m, &meta, d.data(), d.size()) != need ||
      !writeFile(path, d.data(), d.size())) {
    std::fprintf(stderr, "cannot save the state to %s\n", path.c_str());
    return false;
  }
  return true;
}

static int makeTestRom(const std::string& kind, const std::string& path) {
  for (int mapper : nestestrom::MAPPERS) {
    if (kind != "mapper" + std::to_string(mapper)) continue;
    const std::vector<uint8_t> d = nestestrom::build(mapper);
    if (writeFile(path, d.data(), d.size())) return 0;
    std::fprintf(stderr, "cannot write %s\n", path.c_str());
    return 1;
  }
  std::fprintf(stderr, "unknown test ROM kind %s\n", kind.c_str());
  return 2;
}

static int run(std::vector<std::string>& args) {
  if (!args.empty() && args[0] == "--make-test-rom") {
    if (args.size() != 3) { std::fprintf(stderr, "%s", USAGE); return 2; }
    return makeTestRom(args[1], args[2]);
  }
  std::string file, wav, loadState, sav;
  NESRegion region = NES_REGION_AUTO;
  int frames = -1, resetAt = -1, trace = 0;
  bool info = false, test = false, speed = false;
  std::vector<std::pair<int, std::string>> shots, saves;   // saves: frame 0 = at the end
  std::pair<int, std::string> every{0, ""};
  std::vector<PadEvent> pads;
  std::vector<std::pair<unsigned, int>> peeks;
  std::vector<int> texts, hashes;   // frame numbers, 0 = at the end

  auto bad = [](const char* why) {
    std::fprintf(stderr, "%s\n%s", why, USAGE);
    return 2;
  };
  auto split = [](const std::string& s) {
    size_t p = s.find(':');
    return std::make_pair(s.substr(0, p), p == std::string::npos ? std::string() : s.substr(p + 1));
  };
  for (size_t i = 0; i < args.size(); i++) {
    const std::string a = args[i];
    auto next = [&]() -> std::string { return i + 1 < args.size() ? args[++i] : std::string(); };
    if (a == "--load") file = next();
    else if (a == "--region") {
      std::string r = next();
      if (r == "auto") region = NES_REGION_AUTO;
      else if (r == "ntsc") region = NES_REGION_NTSC;
      else if (r == "pal") region = NES_REGION_PAL;
      else if (r == "dendy") region = NES_REGION_DENDY;
      else return bad("unknown region");
    } else if (a == "--frames") frames = std::atoi(next().c_str());
    else if (a == "--shot") {
      auto p = split(next());
      shots.push_back({std::atoi(p.first.c_str()), p.second});
    } else if (a == "--shot-every") {
      auto p = split(next());
      every = {std::atoi(p.first.c_str()), p.second};
    } else if (a == "--wav") wav = next();
    else if (a == "--pad" || a == "--pad2") {
      auto p = split(next());
      auto q = split(p.second);
      bool ok = true;
      PadEvent e{a == "--pad2" ? 1 : 0, std::atoi(p.first.c_str()), q.second.empty() ? 5 : std::atoi(q.second.c_str()),
                 parseButtons(q.first, ok)};
      if (!ok) return bad("unknown button");
      pads.push_back(e);
    } else if (a == "--info") info = true;
    else if (a == "--reset-at") resetAt = std::atoi(next().c_str());
    else if (a == "--peek") {
      auto p = split(next());
      peeks.push_back({(unsigned)std::strtoul(p.first.c_str(), nullptr, 16),
                       p.second.empty() ? 1 : std::atoi(p.second.c_str())});
    } else if (a == "--text" || a == "--hash") {
      std::string v = next();
      (a == "--text" ? texts : hashes).push_back(v == "end" ? 0 : std::atoi(v.c_str()));
    } else if (a == "--trace") trace = std::atoi(next().c_str());
    else if (a == "--test") test = true;
    else if (a == "--speed") speed = true;
    else if (a == "--load-state") loadState = next();
    else if (a == "--save-state") {
      const std::string v = next();
      auto p = split(v);
      // "F:FILE", or a file name alone ("C:\x" is one too).
      if (!p.second.empty() && !p.first.empty() && p.first.find_first_not_of("0123456789") == std::string::npos)
        saves.push_back({std::atoi(p.first.c_str()), p.second});
      else
        saves.push_back({0, v});
    }
    else if (a == "--sav") sav = next();
    else if (a == "--help" || a == "-h") { std::fputs(USAGE, stdout); return 0; }
    else if (!a.empty() && a[0] == '-') return bad(("unknown option " + a).c_str());
    else file = a;
  }
  if (file.empty()) return bad("no file given");
  if (frames < 0) {
    frames = test ? 3600 : 60;
    for (const auto& s : shots) if (s.first > frames) frames = s.first;
    for (const auto& s : saves) if (s.first > frames) frames = s.first;
  }

  std::vector<uint8_t> rom;
  if (!readFile(file, rom)) { std::fprintf(stderr, "cannot read %s\n", file.c_str()); return 2; }
  NESMachine* m = nes_machine_create();
  if (!m) return 2;
  struct Free { NESMachine* m; ~Free() { nes_machine_free(m); } } freeM{m};
  char err[256] = "";
  if (!nes_machine_load_rom(m, rom.data(), rom.size(), file.c_str(), region, err, sizeof err)) {
    std::fprintf(stderr, "%s: %s\n", file.c_str(), err);
    return 1;
  }
  nes_machine_set_audio_rate(m, 48000);
  if (info) {
    NESCartInfo ci;
    nes_machine_cart_info(m, &ci);
    std::printf("name:      %s\nmapper:    %d.%d\nPRG ROM:   %u\nCHR ROM:   %u\nPRG RAM:   %u\nCHR RAM:   %u\n"
                "battery:   %s\nformat:    %s\nCRC32:     %08X\nregion:    %s (using %s)\n",
                ci.name, ci.mapper, ci.submapper, ci.prg_rom, ci.chr_rom, ci.prg_ram, ci.chr_ram,
                ci.battery ? "yes" : "no", ci.nes20 ? "NES 2.0" : "iNES", ci.crc32, regionName(ci.region),
                regionName(nes_machine_region(m)));
  }
  if (!sav.empty()) {
    std::vector<uint8_t> d;
    if (readFile(sav, d) && !nes_machine_battery_write(m, d.data(), d.size())) {
      std::fprintf(stderr, "%s: wrong size for this cartridge, ignored and left as it is\n", sav.c_str());
      sav.clear();
    }
  }
  if (!loadState.empty()) {
    std::vector<uint8_t> d;
    if (!readFile(loadState, d) || !nes_machine_load_state(m, d.data(), d.size(), err, sizeof err)) {
      std::fprintf(stderr, "%s: %s\n", loadState.c_str(), err[0] ? err : "cannot read");
      return 1;
    }
  }

  M6502* cpu = nes_machine_cpu(m);
  for (int i = 0; i < trace; i++) {
    int line, dot;
    nes_machine_beam(m, &line, &dot);
    std::printf("%04X  %02X %02X %02X  A:%02X X:%02X Y:%02X P:%02X SP:%02X PPU:%3d,%3d CYC:%llu\n", cpu->pc,
                nes_machine_peek(m, cpu->pc), nes_machine_peek(m, (uint16_t)(cpu->pc + 1)),
                nes_machine_peek(m, (uint16_t)(cpu->pc + 2)), cpu->a, cpu->x, cpu->y, cpu->p, cpu->s, line, dot,
                (unsigned long long)nes_machine_cycles(m));
    nes_machine_step(m);
  }

  std::vector<int16_t> audio;
  int testResult = -1, resetIn = -1;
  auto t0 = std::chrono::steady_clock::now();
  int f = 1;
  for (; f <= frames; f++) {
    uint8_t pad[2] = {0, 0};
    for (const auto& e : pads)
      if (f >= e.frame && f < e.frame + e.hold) pad[e.port] |= e.buttons;
    nes_machine_set_pad(m, 0, pad[0]);
    nes_machine_set_pad(m, 1, pad[1]);
    if (f == resetAt) nes_machine_reset(m);
    nes_machine_run_frame(m);

    float buf[4096];
    size_t n;
    while ((n = nes_machine_audio_read(m, buf, 4096)) > 0)
      if (!wav.empty())
        for (size_t i = 0; i < n; i++) {
          float v = buf[i] < -1 ? -1 : buf[i] > 1 ? 1 : buf[i];
          audio.push_back((int16_t)(v * 32767.0f));
        }
    for (const auto& s : shots) if (s.first == f) shot(m, s.second);
    if (every.first > 0 && f % every.first == 0) shot(m, every.second + "-" + std::to_string(f) + ".png");
    for (int t : texts) if (t == f) std::fputs(screenText(m).c_str(), stdout);
    for (int h : hashes) if (h == f) std::printf("hash %d: %016llX\n", f, (unsigned long long)fbHash(m));
    for (const auto& s : saves) if (s.first == f && !saveStateFile(m, s.second)) return 1;

    if (test && nes_machine_peek(m, 0x6001) == 0xDE && nes_machine_peek(m, 0x6002) == 0xB0 &&
        nes_machine_peek(m, 0x6003) == 0x61) {
      const uint8_t st = nes_machine_peek(m, 0x6000);
      if (st == 0x81) {                       // press reset, at least 100 ms from now
        if (resetIn < 0) resetIn = 10;
        else if (--resetIn == 0) { nes_machine_reset(m); resetIn = -1; }
      } else if (st < 0x80) {
        testResult = st;
        f++;
        break;
      }
    }
  }
  const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  if (speed) std::printf("speed: %d frames in %.3f s = %.0f frames/s\n", f - 1, secs, (f - 1) / (secs > 0 ? secs : 1e-9));

  for (int t : texts) if (t == 0) std::fputs(screenText(m).c_str(), stdout);
  for (int h : hashes) if (h == 0) std::printf("hash end: %016llX\n", (unsigned long long)fbHash(m));
  for (const auto& p : peeks) {
    std::printf("%04X:", p.first & 0xFFFF);
    for (int i = 0; i < p.second; i++) std::printf(" %02X", nes_machine_peek(m, (uint16_t)(p.first + i)));
    std::printf("\n");
  }
  if (!wav.empty()) writeWav(wav, audio, 48000);
  if (!sav.empty() && nes_machine_battery_size(m)) {
    std::vector<uint8_t> d(nes_machine_battery_size(m));
    nes_machine_battery_read(m, d.data(), d.size());
    if (!writeFile(sav, d.data(), d.size())) std::fprintf(stderr, "cannot write %s\n", sav.c_str());
  }
  for (const auto& sv : saves) if (sv.first == 0 && !saveStateFile(m, sv.second)) return 1;
  if (test) {
    std::string text;
    for (unsigned a = 0x6004; a < 0x8000; a++) {
      const uint8_t c = nes_machine_peek(m, (uint16_t)a);
      if (!c) break;
      text += (char)c;
    }
    if (testResult < 0) {
      std::printf("%s\nTEST: no result after %d frames\n", text.c_str(), frames);
      return 3;
    }
    std::printf("%s\nTEST: %s (code %d)\n", text.c_str(), testResult ? "FAILED" : "PASSED", testResult);
    return testResult ? 1 : 0;
  }
  return 0;
}

int main(int argc, char** argv) {
  std::vector<std::string> args;
#ifdef _WIN32
  (void)argc; (void)argv;
  int n = 0;
  wchar_t** w = CommandLineToArgvW(GetCommandLineW(), &n);
  for (int i = 1; w && i < n; i++) {
    char buf[4096];
    if (WideCharToMultiByte(CP_UTF8, 0, w[i], -1, buf, sizeof buf, nullptr, nullptr)) args.push_back(buf);
  }
#else
  for (int i = 1; i < argc; i++) args.push_back(argv[i]);
#endif
  return run(args);
}
