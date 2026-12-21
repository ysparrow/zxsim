// Port of Tests/ZXMachineTests/Harness.swift (+ Fixtures.swift): Spec wrapper around a ZXMachine.
#pragma once
#include <algorithm>
#include <cctype>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include "../test_util.h"
extern "C" {
#include "zxmachine.h"
}

#define ZX_SKIP(msg) do { MESSAGE("SKIPPED: " << msg); return; } while (0)

namespace zxt {

using Bytes = std::vector<uint8_t>;

inline std::string repo_path(const std::string& p) { return source_dir() + "/" + p; }
inline bool repo_exists(const std::string& p) { return file_exists(repo_path(p)); }
inline Bytes read_repo(const std::string& p) {
  Bytes b;
  bool ok = read_file(repo_path(p), b);
  REQUIRE_MESSAGE(ok, "cannot read " << repo_path(p));
  return b;
}
inline bool slow_tests() {
  const char* v = std::getenv("ZXSLOW");
  return v && std::string(v) == "1";
}
inline std::string last_component(const std::string& p) {
  size_t i = p.find_last_of("/\\");
  return i == std::string::npos ? p : p.substr(i + 1);
}
inline std::string cstr(const char* s) { return std::string(s); }

inline Bytes base64_decode(const std::string& s) {
  Bytes out;
  uint32_t acc = 0; int bits = 0;
  for (char ch : s) {
    int v;
    if (ch >= 'A' && ch <= 'Z') v = ch - 'A';
    else if (ch >= 'a' && ch <= 'z') v = ch - 'a' + 26;
    else if (ch >= '0' && ch <= '9') v = ch - '0' + 52;
    else if (ch == '+') v = 62;
    else if (ch == '/') v = 63;
    else continue;
    acc = (acc << 6) | (uint32_t)v; bits += 6;
    if (bits >= 8) { bits -= 8; out.push_back((uint8_t)((acc >> bits) & 0xFF)); }
  }
  return out;
}

inline std::string join(const std::vector<std::string>& v, const char* sep = "\n") {
  std::string r;
  for (size_t i = 0; i < v.size(); i++) { if (i) r += sep; r += v[i]; }
  return r;
}

inline Bytes cat(Bytes a, const Bytes& b) { a.insert(a.end(), b.begin(), b.end()); return a; }
inline Bytes slice(const Bytes& a, size_t from, size_t to) { return Bytes(a.begin() + from, a.begin() + to); }

struct KeyPos { int row, bit; };

class Spec {
 public:
  ZXMachine* m = nullptr;
  Bytes rom;
  int frame = 0;
  std::vector<float> audio;
  bool recordAudio = false;

  explicit Spec(bool trdos = false, bool kempston = false) {
    rom = read_repo("roms/48.rom");
    m = zx_machine_create(rom.data());
    REQUIRE(m != nullptr);
    zx_machine_set_kempston_enabled(m, kempston ? 1 : 0);
    if (trdos) {
      Bytes t = read_repo("roms/trdos.rom");
      CHECK(zx_machine_load_trdos_rom(m, t.data(), t.size()) == 1);
    }
  }
  ~Spec() { zx_machine_free(m); }
  Spec(const Spec&) = delete;
  Spec& operator=(const Spec&) = delete;

  // MARK: running
  void run(int n) {
    float scratch[4096];
    for (int i = 0; i < n; i++) {
      frame++;
      auto it = scheduled_.find(frame);
      if (it != scheduled_.end())
        for (auto& e : it->second) zx_machine_key(m, e.first.row, e.first.bit, e.second ? 1 : 0);
      zx_machine_run_frame(m);
      size_t c = zx_machine_audio_read(m, scratch, 4096);
      if (recordAudio) audio.insert(audio.end(), scratch, scratch + c);
    }
  }
  const uint8_t* fb() const { return zx_machine_framebuffer(m); }
  uint8_t px(int x, int y) const { return fb()[y * ZX_SCREEN_W + x]; }

  std::pair<bool, std::string> load(const Bytes& data, const std::string& name) {
    char err[256] = {0};
    int ok = zx_machine_load_file(m, data.data(), data.size(), name.c_str(), err, 256);
    return {ok != 0, std::string(err)};
  }
  std::pair<bool, std::string> loadFile(const std::string& path) {
    return load(read_repo(path), last_component(path));
  }

  // MARK: keys
  static bool keyFor(char c, KeyPos& out) {
    static const char rows[8][5] = {{1, 'Z', 'X', 'C', 'V'}, {'A', 'S', 'D', 'F', 'G'}, {'Q', 'W', 'E', 'R', 'T'},
                                    {'1', '2', '3', '4', '5'}, {'0', '9', '8', '7', '6'}, {'P', 'O', 'I', 'U', 'Y'},
                                    {2, 'L', 'K', 'J', 'H'}, {3, 4, 'M', 'N', 'B'}};
    for (int r = 0; r < 8; r++)
      for (int b = 0; b < 5; b++)
        if (rows[r][b] == c) { out = {r, b}; return true; }
    return false;
  }
  static bool symChar(char c, char& out) {
    switch (c) {
      case '"': out = 'P'; return true;
      case ',': out = 'N'; return true;
      case '.': out = 'M'; return true;
      case ';': out = 'O'; return true;
      case ':': out = 'Z'; return true;
      case '_': out = '0'; return true;
      case '-': out = 'J'; return true;
      case '+': out = 'K'; return true;
      case '*': out = 'B'; return true;
      case '=': out = 'L'; return true;
    }
    return false;
  }
  static bool named(const std::string& n, KeyPos& out) {
    std::string u = n;
    for (auto& ch : u) ch = (char)std::toupper((unsigned char)ch);
    if (u == "ENTER") return keyFor(2, out);
    if (u == "SPACE") return keyFor(3, out);
    if (u == "CAPS") return keyFor(1, out);
    if (u == "SYMBOL") return keyFor(4, out);
    if (u.size() == 1) return keyFor(u[0], out);
    return false;
  }
  /// Schedules typing starting `after` frames from now (tokens separated by spaces, chords with +).
  /// Returns the frame at which the typing is finished.
  int type(const std::string& text, int after = 0, int hold = 4, int gap = 6) {
    int t = frame + 1 + after;
    std::vector<std::string> toks;
    {
      size_t i = 0;
      while (i < text.size()) {
        while (i < text.size() && text[i] == ' ') i++;
        size_t j = i;
        while (j < text.size() && text[j] != ' ') j++;
        if (j > i) toks.push_back(text.substr(i, j - i));
        i = j;
      }
    }
    for (auto& tok : toks) {
      std::vector<std::vector<KeyPos>> combos;
      std::vector<std::string> parts;
      {
        size_t s = 0;
        while (true) {
          size_t p = tok.find('+', s);
          parts.push_back(tok.substr(s, p == std::string::npos ? std::string::npos : p - s));
          if (p == std::string::npos) break;
          s = p + 1;
        }
      }
      KeyPos k;
      bool allNamed = parts.size() >= 2;
      if (allNamed) for (auto& p : parts) { KeyPos tmp; if (!named(p, tmp)) { allNamed = false; break; } }
      if (tok.size() > 1 && named(tok, k)) {
        combos.push_back({k});
      } else if (allNamed) {
        std::vector<KeyPos> chord;
        for (auto& p : parts) { KeyPos tmp; named(p, tmp); chord.push_back(tmp); }
        combos.push_back(chord);
      } else {
        for (char ch : tok) {
          char s;
          KeyPos kp, sym;
          if (symChar(ch, s)) {
            named("SYMBOL", sym);
            keyFor(s, kp);
            combos.push_back({sym, kp});
          } else if (keyFor((char)std::toupper((unsigned char)ch), kp)) {
            combos.push_back({kp});
          }
        }
      }
      for (auto& c : combos) {
        for (auto& kk : c) {
          scheduled_[t].push_back({kk, true});
          scheduled_[t + hold].push_back({kk, false});
        }
        t += hold + gap;
      }
    }
    return t;
  }

  // MARK: memory / screen
  uint8_t peek(int a) const { return zx_machine_peek(m, (uint16_t)(a & 0xFFFF)); }
  void poke(int a, uint8_t v) { zx_machine_poke(m, (uint16_t)(a & 0xFFFF), v); }
  void poke(int a, const Bytes& bytes) { for (size_t i = 0; i < bytes.size(); i++) poke(a + (int)i, bytes[i]); }
  Bytes bytes(int a, int n) const {
    Bytes r(n);
    for (int i = 0; i < n; i++) r[i] = peek(a + i);
    return r;
  }

  std::vector<std::string> screenText() const {
    std::vector<std::string> lines;
    for (int row = 0; row < 24; row++) {
      std::string s;
      for (int col = 0; col < 32; col++) {
        uint8_t cell[8];
        bool allZero = true;
        for (int l = 0; l < 8; l++) {
          int y = row * 8 + l;
          cell[l] = peek(0x4000 | ((y & 0xC0) << 5) | ((y & 7) << 8) | ((y & 0x38) << 2) | col);
          if (cell[l]) allZero = false;
        }
        if (allZero) { s += " "; continue; }
        int found = -1;
        for (int c = 0; c < 96 && found < 0; c++)
          if (std::memcmp(&rom[0x3D00 + c * 8], cell, 8) == 0) found = c;
        if (found < 0) s += "?";
        else if (found == 95) s += "\xC2\xA9";
        else s += (char)(32 + found);
      }
      lines.push_back(s);
    }
    return lines;
  }
  bool screenContains(const std::string& t) const { return join(screenText()).find(t) != std::string::npos; }
  /// Runs until the text is on the screen (checking every 5 frames) or maxFrames pass.
  bool runUntil(const std::string& text, int maxFrames) {
    int n = 0;
    while (n < maxFrames) { run(5); n += 5; if (screenContains(text)) return true; }
    return false;
  }
  std::string screenDump() const { return join(screenText()); }

  // MARK: tape-record helpers (TapeRecordTests.swift extension)
  /// Types the text and runs until it has been typed (plus a few frames).
  void typeAndRun(const std::string& text, int extra = 30) {
    int end = type(text);
    run(end - frame + extra);
  }
  /// SAVE with the given (already typed) rest of the command line.
  void save(const std::string& command, int maxFrames = 4000) {
    typeAndRun("S " + command + " ENTER", 10);
    CHECK_MESSAGE(runUntil("Start tape", 100), "no 'Start tape' prompt\n" << screenDump());
    typeAndRun("Z", 0);
    int n = 0;
    while (n < maxFrames && !(screenContains("0 OK") && !screenContains("Start tape"))) { run(5); n += 5; }
    CHECK_MESSAGE(n < maxFrames, "SAVE did not finish\n" << screenDump());
  }
  int recordedCount() const { return zx_machine_recorded_block_count(m); }
  std::string recordedDesc(int i) const { return zx_machine_recorded_block_desc(m, i); }
  std::pair<Bytes, std::string> exportRecorded(ZXTapeFormat fmt) {
    char err[256] = {0};
    size_t need = zx_machine_export_recorded(m, fmt, nullptr, 0, err, 256);
    if (need == 0) return {Bytes(), std::string(err)};
    Bytes buf(need);
    CHECK(zx_machine_export_recorded(m, fmt, buf.data(), need, err, 256) == need);
    return {buf, ""};
  }

 private:
  std::map<int, std::vector<std::pair<KeyPos, bool>>> scheduled_;
};

// MARK: builders

inline Bytes makeTapBlock(uint8_t flag, const Bytes& payload) {
  Bytes b{flag};
  b.insert(b.end(), payload.begin(), payload.end());
  uint8_t x = 0;
  for (uint8_t v : b) x ^= v;
  b.push_back(x);
  Bytes r{(uint8_t)(b.size() & 255), (uint8_t)(b.size() >> 8)};
  r.insert(r.end(), b.begin(), b.end());
  return r;
}
inline Bytes makeCodeTap(const std::string& name, uint16_t start, const Bytes& data) {
  Bytes n(name.begin(), name.end());
  if (n.size() > 10) n.resize(10);
  while (n.size() < 10) n.push_back(32);
  Bytes hdr{3};
  hdr.insert(hdr.end(), n.begin(), n.end());
  hdr.insert(hdr.end(), {(uint8_t)(data.size() & 255), (uint8_t)(data.size() >> 8), (uint8_t)(start & 255),
                         (uint8_t)(start >> 8), 0, 0x80});
  return cat(makeTapBlock(0, hdr), makeTapBlock(0xFF, data));
}
/// .sna (48K) with the given code at 0x8000, PC = 0x8000, interrupts disabled.
inline Bytes makeSna(const Bytes& code, uint8_t border = 0) {
  Bytes d(27 + 49152, 0);
  d[23] = 0x00; d[24] = 0x70;
  d[25] = 1;
  d[26] = border;
  for (size_t i = 0; i < code.size(); i++) d[27 + 0x4000 + i] = code[i];
  d[27 + (0x7000 - 0x4000)] = 0x00; d[27 + (0x7000 - 0x4000) + 1] = 0x80;
  return d;
}

inline Bytes le16(int v) { return {(uint8_t)(v & 255), (uint8_t)((v >> 8) & 255)}; }

}  // namespace zxt
