// Headless test hooks driven by environment variables (see the list at the top of App.cpp).
#include <cstdlib>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <future>
#include <memory>

#include "app/App.h"
#include "platform/Log.h"
#include "platform/Paths.h"

namespace zx {

bool appendToTapeFile(const std::string& path, const Bytes& exported, bool tzx, std::string& err);   // AppMedia.cpp

namespace {

// Matrix position of a plain character (letters/digits) or -1.
bool plainKey(char c, int& row, int& bit) {
    static const char* rows[8] = {"#ZXCV", "ASDFG", "QWERT", "12345", "09876", "POIUY", "#LKJH", "##MNB"};
    if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    for (int r = 0; r < 8; ++r)
        for (int b = 0; b < 5; ++b)
            if (rows[r][b] == c && c != '#') { row = r; bit = b; return true; }
    return false;
}

// Characters typed with SYMBOL SHIFT + key.
bool symChar(char c, int& row, int& bit) {
    static const struct { char ch; char key; } map[] = {
        {'"', 'P'}, {';', 'O'}, {',', 'N'}, {'.', 'M'}, {'-', 'J'}, {'+', 'K'}, {'=', 'L'}, {'*', 'B'}, {'/', 'V'},
        {':', 'Z'}, {'?', 'C'}, {'<', 'R'}, {'>', 'T'}, {'!', '1'}, {'@', '2'}, {'#', '3'}, {'$', '4'}, {'%', '5'},
        {'&', '6'}, {'\'', '7'}, {'(', '8'}, {')', '9'}, {'_', '0'},
    };
    for (const auto& m : map)
        if (m.ch == c) return plainKey(m.key, row, bit);
    return false;
}

bool namedKey(const std::string& tok, int& row, int& bit) {
    std::string u;
    for (char c : tok) u += (c >= 'a' && c <= 'z') ? char(c - 32) : c;
    if (u == "ENTER") { row = 6; bit = 0; return true; }
    if (u == "SPACE") { row = 7; bit = 0; return true; }
    if (u == "CAPS") { row = 0; bit = 0; return true; }
    if (u == "SYMBOL" || u == "SYM") { row = 7; bit = 1; return true; }
    return false;
}

struct KeyRB { int row, bit; };

}  // namespace

void App::initHooks() {
    // ZXSIM_TYPE="frame:text" (same token syntax as zxrun --type): ENTER, SPACE, CAPS, SYMBOL, chords
    // with '+', or strings of single characters. Keys are held 6 frames with a 8-frame gap.
    std::string t = getEnv("ZXSIM_TYPE");
    if (!t.empty()) {
        size_t colon = t.find(':');
        uint64_t frame = colon == std::string::npos ? 0 : std::strtoull(t.c_str(), nullptr, 10);
        std::string text = colon == std::string::npos ? t : t.substr(colon + 1);
        std::vector<std::vector<KeyRB>> combos;
        size_t i = 0;
        while (i < text.size()) {
            while (i < text.size() && text[i] == ' ') ++i;
            size_t j = text.find(' ', i);
            if (j == std::string::npos) j = text.size();
            std::string tok = text.substr(i, j - i);
            i = j;
            if (tok.empty()) continue;
            int r, b;
            if (tok.size() > 1 && namedKey(tok, r, b)) { combos.push_back({{r, b}}); continue; }
            if (tok.find('+') != std::string::npos && tok.size() > 1) {
                std::vector<KeyRB> chord;
                size_t p = 0;
                bool ok = true;
                while (p <= tok.size()) {
                    size_t q = tok.find('+', p);
                    if (q == std::string::npos) q = tok.size();
                    std::string part = tok.substr(p, q - p);
                    p = q + 1;
                    if (namedKey(part, r, b) || (part.size() == 1 && plainKey(part[0], r, b))) chord.push_back({r, b});
                    else { ok = false; break; }
                }
                if (ok && !chord.empty()) { combos.push_back(chord); continue; }
            }
            for (char c : tok) {
                if (plainKey(c, r, b)) combos.push_back({{r, b}});
                else if (symChar(c, r, b)) combos.push_back({{7, 1}, {r, b}});
                else log("hook: cannot type '%c'", c);
            }
        }
        uint64_t f = frame;
        for (const auto& combo : combos) {
            for (const KeyRB& k : combo) typeEvents_.push_back({f, k.row, k.bit, true});
            for (const KeyRB& k : combo) typeEvents_.push_back({f + 6, k.row, k.bit, false});
            f += 14;
        }
        log("hook: typing %zu keys from frame %llu to %llu", combos.size(), (unsigned long long)frame, (unsigned long long)f);
    }
    // ZXSIM_SHOW=keyboard,blocks,nescontrols opens those windows.
    std::string show = getEnv("ZXSIM_SHOW");
    if (show.find("keyboard") != std::string::npos) showSpectrumKeyboard = true;
    if (show.find("blocks") != std::string::npos) showTapeBlocks = true;
    if (show.find("nescontrols") != std::string::npos) openNesControls();
    // ZXSIM_CLICK="frame:x:y[;frame:x:y...]" left-clicks at window point (x,y), mouse held 10 frames.
    {
        std::string c = getEnv("ZXSIM_CLICK");
        size_t p = 0;
        while (p < c.size()) {
            size_t q = c.find(';', p);
            if (q == std::string::npos) q = c.size();
            unsigned long long f = 0; int x = 0, y = 0;
            if (sscanf(c.substr(p, q - p).c_str(), "%llu:%d:%d", &f, &x, &y) == 3) {
                mouseEvents_.push_back({f, float(x), float(y), 0});    // move
                mouseEvents_.push_back({f + 1, float(x), float(y), 1});  // press
                mouseEvents_.push_back({f + 11, float(x), float(y), 2}); // release
            }
            p = q + 1;
        }
        std::stable_sort(mouseEvents_.begin(), mouseEvents_.end(), [](const MouseEvent& a, const MouseEvent& b) { return a.frame < b.frame; });
    }
    { std::string d = getEnv("ZXSIM_INSERT_DISK");   // "B:path.trd"
      if (d.size() > 2 && d[1] == ':') insertDisk(d[0] - 'A', d.substr(2)); }
    if (getEnv("ZXSIM_RECORD_ARM") == "1") { recordArmed = false; toggleRecording(); }
}

void App::runHooks() {
    while (mouseNext_ < mouseEvents_.size() && status.frames >= mouseEvents_[mouseNext_].frame) {
        const MouseEvent& m = mouseEvents_[mouseNext_++];
        SDL_Event e{};
        if (m.kind == 0) { e.type = SDL_EVENT_MOUSE_MOTION; e.motion.windowID = SDL_GetWindowID(window_); e.motion.x = m.x; e.motion.y = m.y; }
        else { e.type = m.kind == 1 ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP; e.button.windowID = SDL_GetWindowID(window_); e.button.button = SDL_BUTTON_LEFT; e.button.down = m.kind == 1; e.button.x = m.x; e.button.y = m.y; e.button.clicks = 1; }
        SDL_PushEvent(&e);
    }
    while (typeNext_ < typeEvents_.size() && status.frames >= typeEvents_[typeNext_].frame) {
        const TypeEvent& e = typeEvents_[typeNext_++];
        emulator_->send(cmd::Key{e.row, e.bit, e.pressed});
    }
}

// Blocking export of the recorded blocks (ZXSIM_SAVE_RECORDED=<file.tap|.tzx>, format by extension) and
// ZXSIM_APPEND_RECORDED=<file.tap|.tzx> (appends like Tape > Append, minus the reinsertion).
void App::finishHooks() {
    {   // ZXSIM_SAVE_DISK="A:out.trd": export that drive as .trd
        std::string d = getEnv("ZXSIM_SAVE_DISK");
        if (d.size() > 2 && d[1] == ':' && emulator_) {
            auto prom = std::make_shared<std::promise<Bytes>>();
            auto fut = prom->get_future();
            emulator_->send(cmd::ExportDisk{d[0] - 'A', [prom](Bytes b) { prom->set_value(std::move(b)); }});
            if (fut.wait_for(std::chrono::seconds(3)) == std::future_status::ready) {
                Bytes b = fut.get();
                log("hook: disk export %zu bytes -> %s", b.size(), d.c_str() + 2);
                if (!b.empty()) paths::writeFile(d.substr(2), b.data(), b.size());
            }
        }
    }
    std::string out = getEnv("ZXSIM_SAVE_RECORDED"), app = getEnv("ZXSIM_APPEND_RECORDED");
    for (int pass = 0; pass < 2; ++pass) {
        const std::string& path = pass == 0 ? out : app;
        if (path.empty() || !emulator_) continue;
        const bool tzx = paths::extensionLower(path) == "tzx";
        auto prom = std::make_shared<std::promise<std::pair<Bytes, std::string>>>();
        auto fut = prom->get_future();
        emulator_->send(cmd::ExportRecorded{tzx, [prom](Bytes d, std::string e) { prom->set_value({std::move(d), std::move(e)}); }});
        if (fut.wait_for(std::chrono::seconds(3)) != std::future_status::ready) { log("hook: export timed out"); continue; }
        auto [data, err] = fut.get();
        if (data.empty()) { log("hook: export failed: %s", err.c_str()); continue; }
        if (pass == 0) {
            log("hook: recorded tape %s (%zu bytes) -> %s", tzx ? "tzx" : "tap", data.size(), path.c_str());
            paths::writeFile(path, data.data(), data.size());
        } else {
            std::string e;
            if (!appendToTapeFile(path, data, tzx, e)) log("hook: append failed: %s", e.c_str());
            else log("hook: appended %zu bytes to %s", data.size(), path.c_str());
        }
    }
}

}  // namespace zx
