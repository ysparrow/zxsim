// zxrun - headless runner for the ZX Spectrum 48K machine core.
// Portable C++17 port of Sources/zxrun/main.swift: same options, defaults and text output.
// Differences: PNGs are encoded with stb_image_write (pixel-identical to the Swift/ImageIO ones,
// but the compressed bytes differ), and paths/arguments are UTF-8 on every platform.
#include <algorithm>
#include <array>
#include <tuple>
#include <chrono>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#include <shellapi.h>
#endif

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include "zxmachine.h"

namespace fs = std::filesystem;

static const char *kUsage =
    "usage: zxrun [options]\n"
    "  --rom FILE            48K ROM (default roms/48.rom)\n"
    "  --trdos FILE          TR-DOS ROM (default roms/trdos.rom if present)\n"
    "  --frames N            number of frames to run (default 100)\n"
    "  --load FILE           load a tap/tzx/wav/trd/scl/sna/z80/zxstate/zip before frame 0\n"
    "  --load-at F:FILE      load a file at frame F\n"
    "                        (a .zxstate restores the saved settings too: fast load, issue 2, ...;\n"
    "                         options you give explicitly, such as --no-fast-load, still win)\n"
    "  --trdos-boot          reset into TR-DOS at frame 0 (after loading)\n"
    "  --no-auto-trdos       do not reset into TR-DOS when a disk is loaded\n"
    "  --auto-load           when a tape is loaded: reset and type LOAD \"\" automatically\n"
    "  --no-fast-load        disable the ROM tape trap (real-time loading)\n"
    "  --no-kempston         disable the Kempston interface on port 0x1F\n"
    "  --issue2              ULA issue 2 EAR behaviour\n"
    "  --no-auto-tape        do not start the tape automatically\n"
    "  --no-fast-save        disable the SA-BYTES trap: SAVE runs in real time and is recorded from the MIC edges\n"
    "  --record              arm edge recording from the start (for custom savers; ROM SAVE is recorded anyway)\n"
    "  --save-tape FILE      write everything that was SAVEd to FILE at the end (.tap or .tzx)\n"
    "  --play-at F           press PLAY on the tape at frame F\n"
    "  --tape-sound          mix the tape EAR signal into the audio\n"
    "  --type F:TEXT         type keys starting at frame F (see below)\n"
    "  --hold N              frames a key is held (default 4), --gap N between keys (default 6; the ROM needs >=5 to see a repeated key)\n"
    "  --shot F:FILE.png     write a screenshot after frame F (F counted from 1)\n"
    "  --shot-every N:PREFIX write PREFIX-<frame>.png every N frames\n"
    "  --text F              print the screen text after frame F ('end' for the last frame)\n"
    "  --text-every N        print the screen text every N frames when it changed\n"
    "  --auto-scroll         answer the ROM \"scroll?\" prompt with a key press\n"
    "  --stop-on TEXT        stop as soon as TEXT appears on the screen\n"
    "  --wav FILE            write the audio (48 kHz mono 16-bit)\n"
    "  --save-z80 F:FILE     save a .z80 v3 snapshot after frame F\n"
    "  --save-state F:FILE   save a complete .zxstate (exact state, replayable) after frame F\n"
    "  --save-disk FILE      export drive A as .trd at the end\n"
    "  --poke-at F:ADDR=VAL  poke memory right before frame F\n"
    "  --peek ADDR[:N]       print N bytes (default 1) of memory at the end\n"
    "  --poke ADDR=VAL       poke memory before frame 0 (decimal or 0x..)\n"
    "  --border-trace F      print the border colour per frame between frame F and the end\n"
    "  --tape-info           print the tape block list and the tape state at the end\n"
    "  --quiet               less output\n"
    "Typing: whitespace-separated tokens. A token is ENTER, SPACE, CAPS, SYMBOL, a chord like\n"
    "  SYMBOL+P or CAPS+1, or a string of single characters typed one after another\n"
    "  (letters/digits are plain keys, punctuation uses SYMBOL SHIFT: \" is SYMBOL+P).\n"
    "  Example: --type '150:J\"\" ENTER'   (LOAD \"\" in K mode)";

using Key = std::pair<int, int>;  // (row, bit)

struct Opt {
    std::string rom = "roms/48.rom";
    std::string trdos = "roms/trdos.rom";
    int frames = 100;
    std::vector<std::string> loads;
    std::vector<std::pair<int, std::string>> loadAt;
    bool trdosBoot = false;
    bool autoTrdos = true;
    bool autoLoad = false;
    bool fastLoad = true;
    bool autoTape = true;
    bool fastSave = true;
    bool record = false;
    bool hasSaveTape = false;
    std::string saveTape;
    bool kempston = true;
    bool issue3 = true;
    std::vector<int> playAt;
    bool tapeSound = false;
    std::vector<std::pair<int, std::string>> types;
    int hold = 4, gap = 6;
    std::vector<std::pair<int, std::string>> shots;
    bool hasShotEvery = false;
    std::pair<int, std::string> shotEvery;
    std::vector<int> texts;
    int textEvery = 0;
    bool hasStopOn = false;
    std::string stopOn;
    bool hasWav = false;
    std::string wav;
    std::vector<std::pair<int, std::string>> saveZ80;
    std::vector<std::pair<int, std::string>> saveState;
    std::set<std::string> explicitSet;  // settings given on the command line (they override a loaded .zxstate)
    std::vector<std::pair<int, int>> pokes;
    bool hasBorderTrace = false;
    int borderTrace = 0;
    bool quiet = false;
    bool tapeInfo = false;
    std::vector<std::tuple<int, int, int>> pokeAt;
    std::vector<std::pair<int, int>> peeks;
    bool hasSaveDisk = false;
    std::string saveDisk;
    bool autoScroll = false;
};

[[noreturn]] static void die(const std::string &s) {
    fflush(stdout);
    fputs((s + "\n").c_str(), stderr);
    exit(2);
}

// Swift Int(String): whole string, optional sign, decimal. Returns false when it is not an integer.
static bool parseInt(const std::string &s, int &out, int base = 10) {
    if (s.empty()) return false;
    size_t i = 0;
    bool neg = false;
    if (s[0] == '+' || s[0] == '-') { neg = s[0] == '-'; i = 1; }
    if (i >= s.size()) return false;
    long long v = 0;
    for (; i < s.size(); i++) {
        char c = s[i];
        int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'z') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'Z') d = c - 'A' + 10;
        else return false;
        if (d >= base) return false;
        v = v * base + d;
        if (v > INT_MAX * 2LL) v = INT_MAX * 2LL;  // saturate; values this large are meaningless here
    }
    out = (int)(neg ? -v : v);
    return true;
}
static int intOr(const std::string &s, int dflt) { int v; return parseInt(s, v) ? v : dflt; }
static int num(const std::string &s) {
    int v;
    if (s.rfind("0x", 0) == 0) return parseInt(s.substr(2), v, 16) ? v : 0;
    return parseInt(s, v) ? v : 0;
}

static std::vector<std::string> splitOn(const std::string &s, char sep, bool omitEmpty) {
    std::vector<std::string> out;
    size_t start = 0;
    for (size_t i = 0; i <= s.size(); i++) {
        if (i == s.size() || s[i] == sep) {
            if (!omitEmpty || i > start) out.push_back(s.substr(start, i - start));
            start = i + 1;
        }
    }
    return out;
}

static std::pair<int, std::string> splitFrame(const std::string &s, const std::string &name) {
    size_t i = s.find(':');
    int f;
    if (i == std::string::npos || !parseInt(s.substr(0, i), f)) die(name + " expects FRAME:VALUE");
    return {f, s.substr(i + 1)};
}

static Opt parseArgs(const std::vector<std::string> &args) {
    Opt o;
    size_t ai = 0;
    auto next = [&](const std::string &name) -> std::string {
        if (ai >= args.size()) die("missing value for " + name);
        return args[ai++];
    };
    while (ai < args.size()) {
        std::string k = args[ai++];
        if (k == "--rom") o.rom = next(k);
        else if (k == "--trdos") o.trdos = next(k);
        else if (k == "--frames") o.frames = intOr(next(k), 100);
        else if (k == "--load") o.loads.push_back(next(k));
        else if (k == "--load-at") o.loadAt.push_back(splitFrame(next(k), k));
        else if (k == "--trdos-boot") o.trdosBoot = true;
        else if (k == "--no-auto-trdos") { o.autoTrdos = false; o.explicitSet.insert(k); }
        else if (k == "--auto-load") { o.autoLoad = true; o.explicitSet.insert(k); }
        else if (k == "--no-fast-load") { o.fastLoad = false; o.explicitSet.insert(k); }
        else if (k == "--no-kempston") { o.kempston = false; o.explicitSet.insert(k); }
        else if (k == "--issue2") { o.issue3 = false; o.explicitSet.insert(k); }
        else if (k == "--no-auto-tape") { o.autoTape = false; o.explicitSet.insert(k); }
        else if (k == "--no-fast-save") { o.fastSave = false; o.explicitSet.insert(k); }
        else if (k == "--record") o.record = true;
        else if (k == "--save-tape") { o.saveTape = next(k); o.hasSaveTape = true; }
        else if (k == "--play-at") o.playAt.push_back(intOr(next(k), 0));
        else if (k == "--tape-sound") { o.tapeSound = true; o.explicitSet.insert(k); }
        else if (k == "--type") o.types.push_back(splitFrame(next(k), k));
        else if (k == "--hold") o.hold = intOr(next(k), 4);
        else if (k == "--gap") o.gap = intOr(next(k), 3);
        else if (k == "--shot") o.shots.push_back(splitFrame(next(k), k));
        else if (k == "--shot-every") { o.shotEvery = splitFrame(next(k), k); o.hasShotEvery = true; }
        else if (k == "--text") { std::string v = next(k); o.texts.push_back(v == "end" ? -1 : intOr(v, -1)); }
        else if (k == "--text-every") o.textEvery = intOr(next(k), 0);
        else if (k == "--stop-on") { o.stopOn = next(k); o.hasStopOn = true; }
        else if (k == "--wav") { o.wav = next(k); o.hasWav = true; }
        else if (k == "--save-z80") o.saveZ80.push_back(splitFrame(next(k), k));
        else if (k == "--save-state") o.saveState.push_back(splitFrame(next(k), k));
        else if (k == "--poke") {
            auto v = splitOn(next(k), '=', true);
            if (v.size() == 2) o.pokes.push_back({num(v[0]), num(v[1])});
        } else if (k == "--border-trace") { o.borderTrace = intOr(next(k), 0); o.hasBorderTrace = true; }
        else if (k == "--tape-info") o.tapeInfo = true;
        else if (k == "--auto-scroll") o.autoScroll = true;
        else if (k == "--save-disk") { o.saveDisk = next(k); o.hasSaveDisk = true; }
        else if (k == "--peek") {
            auto v = splitOn(next(k), ':', true);
            if (v.empty()) die("--peek expects ADDR[:N]");
            o.peeks.push_back({num(v[0]), v.size() > 1 ? num(v[1]) : 1});
        } else if (k == "--poke-at") {
            auto fr = splitFrame(next(k), k);
            auto v = splitOn(fr.second, '=', true);
            if (v.size() == 2) o.pokeAt.push_back({fr.first, num(v[0]), num(v[1])});
        } else if (k == "--quiet") o.quiet = true;
        else if (k == "-h" || k == "--help") { printf("%s\n", kUsage); exit(0); }
        else die("unknown option " + k + "\n" + kUsage);
    }
    return o;
}

// MARK: keyboard

static std::map<char, Key> keyTable;
static Key capsKey, enterKey, spaceKey, symKey;
static const std::map<char, char> symChars = {
    {'"', 'P'}, {',', 'N'}, {'.', 'M'}, {';', 'O'}, {':', 'Z'}, {'+', 'K'}, {'-', 'J'}, {'*', 'B'}, {'/', 'V'}, {'=', 'L'},
    {'<', 'R'}, {'>', 'T'}, {'(', '8'}, {')', '9'}, {'$', '4'}, {'#', '3'}, {'!', '1'}, {'@', '2'}, {'%', '5'}, {'&', '6'},
    {'\'', '7'}, {'_', '0'}, {'?', 'C'}, {'^', 'H'},
};

static void initKeys() {
    const char rows[8][5] = {
        {'\1', 'Z', 'X', 'C', 'V'}, {'A', 'S', 'D', 'F', 'G'}, {'Q', 'W', 'E', 'R', 'T'}, {'1', '2', '3', '4', '5'},
        {'0', '9', '8', '7', '6'},  {'P', 'O', 'I', 'U', 'Y'}, {'\2', 'L', 'K', 'J', 'H'}, {'\3', '\4', 'M', 'N', 'B'},
    };
    for (int r = 0; r < 8; r++)
        for (int b = 0; b < 5; b++) keyTable[rows[r][b]] = {r, b};
    capsKey = keyTable['\1'];
    enterKey = keyTable['\2'];
    spaceKey = keyTable['\3'];
    symKey = keyTable['\4'];
}

static char upperAscii(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c; }
static std::string upperStr(std::string s) { for (auto &c : s) c = upperAscii(c); return s; }

// Split a UTF-8 string into code points (each returned as its byte sequence).
static std::vector<std::string> codePoints(const std::string &s) {
    std::vector<std::string> out;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
        if (i + n > s.size()) n = s.size() - i;
        out.push_back(s.substr(i, n));
        i += n;
    }
    return out;
}

static bool keyByName(const std::string &n, Key &out) {
    std::string u = upperStr(n);
    if (u == "ENTER") { out = enterKey; return true; }
    if (u == "SPACE") { out = spaceKey; return true; }
    if (u == "CAPS" || u == "CS" || u == "CAPSSHIFT") { out = capsKey; return true; }
    if (u == "SYMBOL" || u == "SYM" || u == "SS" || u == "SYMBOLSHIFT") { out = symKey; return true; }
    if (codePoints(n).size() == 1 && n.size() == 1) {
        auto it = keyTable.find(upperAscii(n[0]));
        if (it != keyTable.end()) { out = it->second; return true; }
    }
    return false;
}

// Each element: keys pressed together.
static std::vector<std::vector<Key>> parseTyping(const std::string &text) {
    std::vector<std::vector<Key>> out;
    for (const std::string &tok : splitOn(
             [&] { std::string t = text; for (auto &c : t) if (c == '\n' || c == '\t') c = ' '; return t; }(), ' ', true)) {
        Key k;
        size_t cnt = codePoints(tok).size();
        if (keyByName(tok, k) && cnt > 1) { out.push_back({k}); continue; }
        auto parts = splitOn(tok, '+', false);
        if (parts.size() >= 2) {
            std::vector<Key> keys;
            bool all = true;
            for (auto &p : parts) {
                Key kk;
                if (!keyByName(p, kk)) { all = false; break; }
                keys.push_back(kk);
            }
            if (all) { out.push_back(keys); continue; }
        }
        for (const std::string &ch : codePoints(tok)) {
            if (ch.size() == 1) {
                auto s = symChars.find(ch[0]);
                if (s != symChars.end()) { out.push_back({symKey, keyTable[s->second]}); continue; }
                auto it = keyTable.find(upperAscii(ch[0]));
                if (it != keyTable.end()) { out.push_back({it->second}); continue; }
            }
            fflush(stdout);
            fprintf(stderr, "warning: cannot type '%s'\n", ch.c_str());
        }
    }
    return out;
}

// MARK: files and output

static fs::path u8path(const std::string &s) { return fs::u8path(s); }

static bool writeFile(const std::string &path, const uint8_t *data, size_t n) {
    std::ofstream f(u8path(path), std::ios::binary | std::ios::trunc);
    if (!f) return false;
    if (n) f.write((const char *)data, (std::streamsize)n);
    return (bool)f;
}

static bool readFileOpt(const std::string &path, std::vector<uint8_t> &out) {
    std::ifstream f(u8path(path), std::ios::binary);
    if (!f) return false;
    f.seekg(0, std::ios::end);
    std::streamoff n = f.tellg();
    if (n < 0) return false;
    f.seekg(0);
    out.resize((size_t)n);
    if (n) f.read((char *)out.data(), n);
    return (bool)f || f.eof();
}

static std::vector<uint8_t> readFile(const std::string &p) {
    std::vector<uint8_t> d;
    if (!readFileOpt(p, d)) die("cannot read " + p);
    return d;
}

static bool fileExists(const std::string &p) {
    std::error_code ec;
    return fs::exists(u8path(p), ec);
}

static uint32_t g_palette[16];
static void initPalette() {
    for (uint32_t i = 0; i < 16; i++) {
        uint32_t v = (i & 8) ? 255 : 205;
        uint32_t b = (i & 1) ? v : 0, r = (i & 2) ? v : 0, g = (i & 4) ? v : 0;
        g_palette[i] = 0xFF000000u | (b << 16) | (g << 8) | r;  // RGBA little-endian: R in low byte
    }
}

static void pngSink(void *ctx, void *data, int size) {
    auto *v = (std::vector<uint8_t> *)ctx;
    v->insert(v->end(), (uint8_t *)data, (uint8_t *)data + size);
}

// PNG of a framebuffer (352x296 palette indices) in the plain palette, RGBA 8 bit.
static bool pngData(const uint8_t *fb, std::vector<uint8_t> &out) {
    const int w = ZX_SCREEN_W, h = ZX_SCREEN_H;
    std::vector<uint8_t> px((size_t)w * h * 4);
    for (int i = 0; i < w * h; i++) {
        uint32_t c = g_palette[fb[i] & 15];
        px[i * 4 + 0] = (uint8_t)(c & 0xFF);
        px[i * 4 + 1] = (uint8_t)((c >> 8) & 0xFF);
        px[i * 4 + 2] = (uint8_t)((c >> 16) & 0xFF);
        px[i * 4 + 3] = (uint8_t)(c >> 24);
    }
    out.clear();
    return stbi_write_png_to_func(pngSink, &out, w, h, 4, px.data(), w * 4) != 0;
}

static void writePNG(const uint8_t *fb, const std::string &path) {
    std::vector<uint8_t> d;
    if (!pngData(fb, d) || !writeFile(path, d.data(), d.size())) {
        fflush(stdout);
        fprintf(stderr, "failed to write %s\n", path.c_str());
    }
}

static void writeWAV(const std::vector<float> &samples, int rate, const std::string &path) {
    std::vector<uint8_t> d;
    auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; i++) d.push_back((uint8_t)(v >> (8 * i))); };
    auto u16 = [&](uint16_t v) { for (int i = 0; i < 2; i++) d.push_back((uint8_t)(v >> (8 * i))); };
    auto tag = [&](const char *s) { d.insert(d.end(), s, s + strlen(s)); };
    tag("RIFF"); u32((uint32_t)(36 + samples.size() * 2)); tag("WAVEfmt ");
    u32(16); u16(1); u16(1); u32((uint32_t)rate); u32((uint32_t)(rate * 2)); u16(2); u16(16);
    tag("data"); u32((uint32_t)(samples.size() * 2));
    for (float s : samples) {
        float c = std::max(-1.0f, std::min(1.0f, s)) * 32767.0f;
        u16((uint16_t)(int16_t)c);  // truncation toward zero, as Swift Int16(Float)
    }
    writeFile(path, d.data(), d.size());
}

// 32x24 text read off the screen bitmap by matching cells with the ROM font.
static std::vector<std::string> screenText(ZXMachine *m, const std::vector<uint8_t> &rom) {
    static std::vector<std::array<uint8_t, 8>> font;
    if (font.empty()) {
        for (int c = 0; c < 96; c++) {
            std::array<uint8_t, 8> g;
            for (int i = 0; i < 8; i++) g[i] = rom[0x3D00 + c * 8 + i];
            font.push_back(g);
        }
    }
    std::vector<std::string> lines;
    for (int row = 0; row < 24; row++) {
        std::string s;
        for (int col = 0; col < 32; col++) {
            std::array<uint8_t, 8> cell, inv;
            bool allZero = true, allFF = true;
            for (int l = 0; l < 8; l++) {
                int y = row * 8 + l;
                int addr = 0x4000 | ((y & 0xC0) << 5) | ((y & 7) << 8) | ((y & 0x38) << 2) | col;
                cell[l] = zx_machine_peek(m, (uint16_t)addr);
                inv[l] = (uint8_t)~cell[l];
                if (cell[l] != 0) allZero = false;
                if (cell[l] != 0xFF) allFF = false;
            }
            std::string ch = "?";
            auto find = [&](const std::array<uint8_t, 8> &g) {
                for (size_t i = 0; i < font.size(); i++) if (font[i] == g) return (int)i;
                return -1;
            };
            int i;
            if (allZero) ch = " ";
            else if ((i = find(cell)) >= 0) ch = i == 95 ? "\xC2\xA9" : std::string(1, (char)(32 + i));
            else if ((i = find(inv)) >= 0) { ch = std::string(1, (char)(32 + i)); if (ch == " ") ch = "\xE2\x96\x88"; }
            else if (allFF) ch = "\xE2\x96\x88";
            s += ch;
        }
        lines.push_back(s);
    }
    return lines;
}

static std::string cstr(const char *a, size_t n) {
    size_t l = 0;
    while (l < n && a[l]) l++;
    return std::string(a, l);
}

static std::string lastComponent(const std::string &p) {
    size_t i = p.find_last_of("/\\");
    return i == std::string::npos ? p : p.substr(i + 1);
}
static std::string deletingExt(const std::string &n) {
    size_t i = n.find_last_of('.');
    return (i == std::string::npos || i == 0) ? n : n.substr(0, i);
}
static std::string lower(std::string s) { for (auto &c : s) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a'); return s; }
static bool hasSuffix(const std::string &s, const std::string &suf) { return s.size() >= suf.size() && s.compare(s.size() - suf.size(), suf.size(), suf) == 0; }

// MARK: main

static Opt o;
static ZXMachine *m = nullptr;
static std::string stateTitle = "zxrun";

static void reapplyExplicitSettings() {
    auto has = [&](const char *k) { return o.explicitSet.count(k) != 0; };
    if (has("--no-fast-load")) zx_machine_set_fast_load(m, 0);
    if (has("--no-auto-tape")) zx_machine_set_auto_tape(m, 0);
    if (has("--no-auto-trdos")) zx_machine_set_auto_trdos(m, 0);
    if (has("--auto-load")) zx_machine_set_auto_load(m, 1);
    if (has("--no-kempston")) zx_machine_set_kempston_enabled(m, 0);
    if (has("--issue2")) zx_machine_set_issue3(m, 0);
    if (has("--tape-sound")) zx_machine_set_tape_sound(m, 1);
}

static void loadMedia(const std::string &path) {
    std::vector<uint8_t> d = readFile(path);
    char err[256] = {0};
    std::string name = lastComponent(path);
    bool isState = hasSuffix(lower(path), ".zxstate");
    int ok = isState ? zx_machine_load_state_ex(m, d.data(), d.size(), ZX_STATE_APPLY_SETTINGS, err, 256)
                     : zx_machine_load_file(m, d.data(), d.size(), name.c_str(), err, 256);
    std::string msg = cstr(err, 256);
    if (ok == 0) die("load " + path + " failed: " + msg);
    if (isState) reapplyExplicitSettings();
    stateTitle = deletingExt(name);
    if (!o.quiet) printf("loaded %s%s\n", path.c_str(), msg.empty() ? "" : (" (" + msg + ")").c_str());
}

static std::vector<std::string> utf8Args(int argc, char **argv) {
    std::vector<std::string> a;
#ifdef _WIN32
    (void)argc; (void)argv;
    int n = 0;
    LPWSTR *w = CommandLineToArgvW(GetCommandLineW(), &n);
    for (int i = 1; i < n; i++) {
        int len = WideCharToMultiByte(CP_UTF8, 0, w[i], -1, nullptr, 0, nullptr, nullptr);
        std::string s((size_t)std::max(len - 1, 0), '\0');
        if (len > 1) WideCharToMultiByte(CP_UTF8, 0, w[i], -1, &s[0], len, nullptr, nullptr);
        a.push_back(s);
    }
    LocalFree(w);
#else
    for (int i = 1; i < argc; i++) a.push_back(argv[i]);
#endif
    return a;
}

int main(int argc, char **argv) {
#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY);  // no CRLF translation: output is byte-identical to the Mac one
    _setmode(_fileno(stderr), _O_BINARY);
    SetConsoleOutputCP(CP_UTF8);
#endif
    initKeys();
    initPalette();
    o = parseArgs(utf8Args(argc, argv));

    std::vector<uint8_t> rom = readFile(o.rom);
    if (rom.size() != 16384) die("ROM must be 16384 bytes");
    m = zx_machine_create(rom.data());
    if (!m) die("create failed");
    if (fileExists(o.trdos)) {
        std::vector<uint8_t> t = readFile(o.trdos);
        zx_machine_load_trdos_rom(m, t.data(), t.size());
    }
    zx_machine_set_audio_rate(m, 48000);
    zx_machine_set_fast_load(m, o.fastLoad);
    zx_machine_set_auto_tape(m, o.autoTape);
    zx_machine_set_fast_save(m, o.fastSave);
    if (o.record) zx_machine_tape_record(m, 1);
    zx_machine_set_auto_trdos(m, o.autoTrdos);
    zx_machine_set_auto_load(m, o.autoLoad);
    zx_machine_set_kempston_enabled(m, o.kempston);
    zx_machine_set_issue3(m, o.issue3);
    zx_machine_set_tape_sound(m, o.tapeSound);

    for (auto &p : o.loads) loadMedia(p);
    if (o.trdosBoot) zx_machine_reset_trdos(m);
    for (auto &p : o.pokes) zx_machine_poke(m, (uint16_t)p.first, (uint8_t)p.second);

    // key schedule: frame -> list of (key, pressed)
    std::map<int, std::vector<std::pair<Key, bool>>> keyEvents;
    for (auto &ty : o.types) {
        int t = ty.first;
        for (auto &combo : parseTyping(ty.second)) {
            for (auto &k : combo) keyEvents[t].push_back({k, true});
            for (auto &k : combo) keyEvents[t + o.hold].push_back({k, false});
            t += o.hold + o.gap;
        }
        if (!o.quiet) printf("typing '%s' frames %d..%d\n", ty.second.c_str(), ty.first, t);
    }

    std::vector<float> audio;
    std::vector<float> scratch(8192);
    auto start = std::chrono::steady_clock::now();
    std::vector<std::string> lastText;
    int frameDone = 0, scrollRelease = 0, stopAt = 0, prevBorder = -1;
    auto printText = [&](int f) {
        printf("--- screen text at frame %d ---\n", f);
        for (auto &l : screenText(m, rom)) printf("%s\n", l.c_str());
    };
    for (int f = 1; f <= std::max(1, o.frames); f++) {
        for (auto &la : o.loadAt) if (la.first == f) loadMedia(la.second);
        for (int fr : o.playAt) if (fr == f) { if (ZXTape *t = zx_machine_tape(m)) zx_tape_play(t); }
        for (auto &pa : o.pokeAt)
            if (std::get<0>(pa) == f) zx_machine_poke(m, (uint16_t)std::get<1>(pa), (uint8_t)std::get<2>(pa));
        auto ev = keyEvents.find(f);
        if (ev != keyEvents.end())
            for (auto &e : ev->second) zx_machine_key(m, e.first.first, e.first.second, e.second ? 1 : 0);
        if (o.autoScroll) {
            if (scrollRelease > 0 && f >= scrollRelease) { zx_machine_key(m, 5, 4, 0); scrollRelease = 0; }
            else if (scrollRelease == 0 && f % 3 == 0 && screenText(m, rom)[23].find("scroll?") != std::string::npos) {
                zx_machine_key(m, 5, 4, 1);
                scrollRelease = f + 4;
            }
        }
        zx_machine_run_frame(m);
        frameDone = f;
        size_t n = zx_machine_audio_read(m, scratch.data(), scratch.size());
        if (o.hasWav) audio.insert(audio.end(), scratch.begin(), scratch.begin() + n);
        const uint8_t *fb = zx_machine_framebuffer(m);
        for (auto &s : o.shots) if (s.first == f) writePNG(fb, s.second);
        if (o.hasShotEvery && o.shotEvery.first > 0 && f % o.shotEvery.first == 0)
            writePNG(fb, o.shotEvery.second + "-" + std::to_string(f) + ".png");
        for (auto &z : o.saveZ80) {
            if (z.first != f) continue;
            size_t sz = zx_machine_save_z80(m, nullptr, 0);
            std::vector<uint8_t> buf(sz);
            zx_machine_save_z80(m, buf.data(), sz);
            writeFile(z.second, buf.data(), buf.size());  // errors ignored, as in the Swift version
        }
        for (auto &st : o.saveState) {
            if (st.first != f) continue;
            std::vector<uint8_t> png;
            bool havePng = pngData(fb, png);
            ZXStateMeta meta;
            memset(&meta, 0, sizeof meta);
            meta.created = (uint64_t)time(nullptr);
            meta.title = stateTitle.c_str();
            if (havePng) { meta.thumb = png.data(); meta.thumb_len = png.size(); meta.thumb_format = ZX_THUMB_PNG; }
            size_t sz = zx_machine_save_state(m, &meta, nullptr, 0);
            std::vector<uint8_t> buf(sz);
            if (sz > 0) zx_machine_save_state(m, &meta, buf.data(), sz);
            if (buf.empty() || !writeFile(st.second, buf.data(), buf.size())) die("could not save state to " + st.second);
            if (!o.quiet) printf("saved state %s (%zu bytes) after frame %d\n", st.second.c_str(), buf.size(), f);
        }
        if (std::find(o.texts.begin(), o.texts.end(), f) != o.texts.end()) printText(f);
        if (o.textEvery > 0 && f % o.textEvery == 0) {
            auto t = screenText(m, rom);
            if (t != lastText) { printText(f); lastText = t; }
        }
        if (o.hasBorderTrace && f >= o.borderTrace) {
            int b = zx_machine_border(m);
            if (b != prevBorder) { printf("frame %d: border %d\n", f, b); prevBorder = b; }
        }
        if (stopAt > 0 && f >= stopAt) break;
        if (o.hasStopOn && stopAt == 0 && f % 5 == 0) {
            auto t = screenText(m, rom);
            std::string joined;
            for (size_t i = 0; i < t.size(); i++) { if (i) joined += "\n"; joined += t[i]; }
            if (joined.find(o.stopOn) != std::string::npos) {
                stopAt = f + 25;
                printf("stop-on text found at frame %d\n", f);
            }
        }
    }
    double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    if (std::find(o.texts.begin(), o.texts.end(), -1) != o.texts.end()) {
        printf("--- screen text at end (frame %d) ---\n", frameDone);
        for (auto &l : screenText(m, rom)) printf("%s\n", l.c_str());
    }
    for (auto &pk : o.peeks) {
        printf("%04X:", pk.first);
        for (int i = 0; i < pk.second; i++) printf(" %02X", zx_machine_peek(m, (uint16_t)((pk.first + i) & 0xFFFF)));
        printf("\n");
    }
    if (o.hasSaveDisk) {
        if (ZXBeta *b = zx_machine_beta(m)) {
            size_t n = zx_beta_export_trd(b, 0, nullptr, 0);
            std::vector<uint8_t> buf(n);
            zx_beta_export_trd(b, 0, buf.data(), n);
            writeFile(o.saveDisk, buf.data(), buf.size());
            printf("disk A exported (%zu bytes), dirty=%d\n", n, zx_beta_is_dirty(b, 0));
        }
    }
    if (o.tapeInfo) {
        if (ZXTape *t = zx_machine_tape(m)) {
            int n = zx_tape_block_count(t);
            for (int i = 0; i < n; i++) printf("block %d: %s\n", i, zx_tape_block_desc(t, i));
            printf("current block %d, playing %d, at end %d\n", zx_tape_current_block(t), zx_tape_is_playing(t), zx_tape_at_end(t));
        }
    }
    int recordedBlocks = zx_machine_recorded_block_count(m);
    if (o.hasSaveTape || o.record)
        for (int i = 0; i < recordedBlocks; i++) printf("recorded block %d: %s\n", i, zx_machine_recorded_block_desc(m, i));
    if (o.hasSaveTape) {
        const std::string &path = o.saveTape;
        ZXTapeFormat fmt = hasSuffix(lower(path), ".tzx") ? ZX_TAPE_TZX : ZX_TAPE_TAP;
        char err[256] = {0};
        size_t need = zx_machine_export_recorded(m, fmt, nullptr, 0, err, sizeof err);
        if (need == 0) die("--save-tape: " + cstr(err, sizeof err));
        std::vector<uint8_t> buf(need);
        zx_machine_export_recorded(m, fmt, buf.data(), need, err, sizeof err);
        if (!writeFile(path, buf.data(), buf.size())) die("--save-tape: cannot write " + path);
        printf("recorded tape written to %s (%zu bytes, %d blocks)\n", path.c_str(), need, recordedBlocks);
    }
    if (o.hasWav) writeWAV(audio, 48000, o.wav);
    if (!o.quiet) {
        double emu = (double)frameDone * ZX_TSTATES_PER_FRAME / ZX_CPU_CLOCK;
        printf("%d frames in %.2fs (%.1fx real time), border=%d, pc=%04X\n", frameDone, dt, emu / std::max(dt, 1e-9),
               (int)zx_machine_border(m), (unsigned)zx_machine_pc(m));
    }
    zx_machine_free(m);
    return 0;
}
