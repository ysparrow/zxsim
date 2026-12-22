#include "emu/StateCodec.h"

#include <algorithm>
#include <chrono>
#include <iterator>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "nesmachine.h"
#include "stb_image_write.h"
#include "zxmachine.h"

namespace fs = std::filesystem;

namespace zx {

namespace {

fs::path toPath(const std::string& s) { return fs::u8path(s); }
std::string fromPath(const fs::path& p) { return p.u8string(); }

// Number of UTF-8 code points in s[0, bytes).
size_t prefixBytesForCodepoints(const std::string& s, size_t maxCp) {
    size_t cp = 0, i = 0;
    while (i < s.size()) {
        if ((uint8_t(s[i]) & 0xC0) != 0x80) {
            if (cp == maxCp) break;
            ++cp;
        }
        ++i;
    }
    return i;
}

bool isTrimChar(char c, bool dots) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || (dots && c == '.'); }

std::string trim(const std::string& s, bool dots) {
    size_t a = 0, b = s.size();
    while (a < b && isTrimChar(s[a], dots)) ++a;
    while (b > a && isTrimChar(s[b - 1], dots)) --b;
    return s.substr(a, b - a);
}

const char* fallbackName(MachineKind m) { return m == MachineKind::Nes ? "NES" : "Spectrum"; }

}  // namespace

std::string fileExtension(const std::string& name) {
    size_t i = name.find_last_of("./\\");
    if (i == std::string::npos || name[i] != '.') return {};
    std::string e = name.substr(i + 1);
    for (char& c : e) c = (c >= 'A' && c <= 'Z') ? char(c + 32) : c;
    return e;
}

bool isSupportedExtension(const std::string& e) {
    static const char* const k[] = {"tap", "tzx", "wav", "trd", "scl", "sna", "z80", "zxstate", "zip", "nes", "nesstate"};
    for (const char* x : k)
        if (e == x) return true;
    return false;
}

// ---------------------------------------------------------------------------------------------
// StateCodec

namespace state {

namespace {
// Plain (ideal) palette: index bit0 B, bit1 R, bit2 G, bit3 bright.
void plainRgb(int i, uint8_t& r, uint8_t& g, uint8_t& b) {
    const uint8_t v = (i & 8) ? 255 : 205;
    b = (i & 1) ? v : 0;
    r = (i & 2) ? v : 0;
    g = (i & 4) ? v : 0;
}
}  // namespace

Bytes png(const uint8_t* fb) {
    if (!fb) return {};
    const int w = ZX_SCREEN_W, h = ZX_SCREEN_H;
    std::vector<uint8_t> rgb(size_t(w) * h * 3);
    uint8_t pal[16][3];
    for (int i = 0; i < 16; ++i) plainRgb(i, pal[i][0], pal[i][1], pal[i][2]);
    for (size_t i = 0; i < size_t(w) * h; ++i) std::memcpy(&rgb[i * 3], pal[fb[i] & 15], 3);
    return pngRgb(rgb.data(), w, h);
}

Bytes pngRgb(const uint8_t* rgb, int w, int h) {
    Bytes out;
    auto sink = [](void* ctx, void* data, int size) {
        auto* o = static_cast<Bytes*>(ctx);
        o->insert(o->end(), static_cast<uint8_t*>(data), static_cast<uint8_t*>(data) + size);
    };
    if (!stbi_write_png_to_func(sink, &out, w, h, 3, rgb, w * 3)) return {};
    return out;
}

Bytes save(ZXMachine* m, const std::string& title, int64_t created) {
    Bytes thumb = png(zx_machine_framebuffer(m));
    ZXStateMeta meta{};
    meta.title = title.c_str();
    meta.created = uint64_t(std::max<int64_t>(0, created));
    if (!thumb.empty()) {
        meta.thumb = thumb.data();
        meta.thumb_len = thumb.size();
        meta.thumb_format = ZX_THUMB_PNG;
    }
    size_t n = zx_machine_save_state(m, &meta, nullptr, 0);
    if (n == 0) return {};
    Bytes buf(n);
    return zx_machine_save_state(m, &meta, buf.data(), n) == n ? buf : Bytes{};
}

bool load(ZXMachine* m, const Bytes& data, std::string& error, std::string& warning) {
    char err[256];
    err[0] = 0;
    error.clear();
    warning.clear();
    int ok = zx_machine_load_state(m, data.data(), data.size(), err, sizeof err);
    err[sizeof err - 1] = 0;
    if (!ok) { error = err[0] ? err : "The state could not be loaded."; return false; }
    warning = err;
    return true;
}

Bytes z80(ZXMachine* m) {
    size_t n = zx_machine_save_z80(m, nullptr, 0);
    if (n == 0) return {};
    Bytes buf(n);
    return zx_machine_save_z80(m, buf.data(), n) == n ? buf : Bytes{};
}

std::optional<StateSummary> summary(const Bytes& data) {
    ZXStateInfo info{};
    char err[128];
    err[0] = 0;
    if (!zx_state_read_info(data.data(), data.size(), &info, err, sizeof err)) return std::nullopt;
    StateSummary s;
    if (info.title) s.title.assign(info.title, info.title_len);
    s.created = int64_t(info.created);
    s.frames = info.frames;
    s.hasTape = info.has_tape != 0;
    for (int d = 0; d < 4; ++d)
        if (info.drive_mask & (1u << d)) s.drives.push_back(d);
    s.inTRDOS = info.trdos_paged != 0;
    if (info.thumb_format == ZX_THUMB_PNG && info.thumb) s.thumbnail.assign(info.thumb, info.thumb + info.thumb_len);
    return s;
}

std::optional<MachineKind> machineOfFile(const std::string& path) {
    const std::string e = fileExtension(path);
    if (e == kExtension) return MachineKind::Spectrum;
    if (e == kNesExtension) return MachineKind::Nes;
    return std::nullopt;
}

std::optional<StateSummary> nesSummary(const Bytes& data, std::string* error) {
    NESStateInfo info{};
    char err[256] = "";
    if (!nes_state_read_info(data.data(), data.size(), &info, err, sizeof err)) {
        if (error) *error = err[0] ? err : "This is not a NES saved state.";
        return std::nullopt;
    }
    StateSummary s;
    s.machine = MachineKind::Nes;
    if (info.title) s.title.assign(info.title, info.title_len);
    s.created = int64_t(info.created);
    s.frames = info.frames;
    s.romCRC = info.rom_crc32;
    if (info.rom_name) s.romName.assign(info.rom_name, info.rom_name_len);
    if (info.thumb_format == NES_THUMB_PNG && info.thumb) s.thumbnail.assign(info.thumb, info.thumb + info.thumb_len);
    return s;
}

}  // namespace state

// ---------------------------------------------------------------------------------------------
// StateEntry / StateStore

const char* StateEntry::kindName() const {
    switch (kind) {
        case Kind::Quick: return "Quick save";
        case Kind::Auto: return "Auto-save";
        default: return "Saved";
    }
}

std::string StateEntry::contents() const {
    std::string s;
    auto add = [&](const std::string& p) { if (!s.empty()) s += ", "; s += p; };
    if (summary.hasTape) add("tape");
    if (!summary.drives.empty()) {
        std::string d = "disk ";
        for (size_t i = 0; i < summary.drives.size(); ++i) {
            if (i) d += '+';
            d += char('A' + summary.drives[i]);
        }
        add(d);
    }
    if (summary.inTRDOS) add("in TR-DOS");
    return s;
}

StateStore::StateStore(std::string directory) {
    while (directory.size() > 1 && (directory.back() == '/' || directory.back() == '\\')) directory.pop_back();
    dir_ = std::move(directory);
}

StateStore StateStore::standard(const std::string& prefDir) {
    if (const char* p = std::getenv("ZXSIM_STATES_DIR"); p && *p) return StateStore(p);
    return StateStore(prefDir + "States");
}

std::string StateStore::sanitize(const std::string& name) {
    std::string s = name;
    for (char& c : s)
        if (uint8_t(c) < 32 || std::strchr("/\\:*?\"<>|", c)) c = '_';
    s = trim(s, true);
    if (prefixBytesForCodepoints(s, 80) < s.size()) s = trim(s.substr(0, prefixBytesForCodepoints(s, 80)), false);
    return s.empty() ? "Spectrum" : s;
}

std::string StateStore::programName(const std::string& fileName) {
    std::string s = fileName;
    for (;;) {
        std::string ext = fileExtension(s);
        if (ext.empty() || !isSupportedExtension(ext)) break;
        s.resize(s.size() - ext.size() - 1);
    }
    return s;
}

std::string StateStore::quickPath(const std::string& program, MachineKind machine) const {
    return dir_ + "/" + sanitize(program.empty() ? fallbackName(machine) : program) + kQuickSuffix + "." + state::extensionFor(machine);
}

std::string StateStore::autosavePath(MachineKind machine) const {
    return dir_ + "/" + kAutosaveName + "." + state::extensionFor(machine);
}

std::optional<StateEntry> StateStore::newestAutosave() const {
    // By file time: the header only has whole seconds, and both machines may be saved at one quit.
    std::error_code ec1, ec2;
    const std::string a = autosavePath(MachineKind::Spectrum), b = autosavePath(MachineKind::Nes);
    const auto ta = fs::last_write_time(toPath(a), ec1), tb = fs::last_write_time(toPath(b), ec2);
    auto ea = ec1 ? std::nullopt : entry(a), eb = ec2 ? std::nullopt : entry(b);
    if (ea && eb) return ta > tb ? ea : eb;
    return ea ? ea : eb;
}

std::string StateStore::suggestedName(const std::string& program, int64_t when, MachineKind machine) const {
    char buf[32];
    std::time_t t = std::time_t(when);
    std::tm tmv{};
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    std::strftime(buf, sizeof buf, "%Y-%m-%d %H.%M.%S", &tmv);
    return sanitize(program.empty() ? fallbackName(machine) : program) + " " + buf + "." + state::extensionFor(machine);
}

StateEntry::Kind StateStore::kind(const std::string& path) {
    std::string n = fromPath(toPath(path).filename());
    size_t dot = n.find_last_of('.');
    std::string base = dot == std::string::npos ? n : n.substr(0, dot);
    if (base == kAutosaveName) return StateEntry::Kind::Auto;
    const std::string q = kQuickSuffix;
    if (base.size() >= q.size() && base.compare(base.size() - q.size(), q.size(), q) == 0) return StateEntry::Kind::Quick;
    return StateEntry::Kind::Saved;
}

std::string StateStore::ensureDirectory() const {
    std::error_code ec;
    fs::create_directories(toPath(dir_), ec);
    return ec ? ec.message() : std::string();
}

std::optional<StateEntry> StateStore::entry(const std::string& path) const {
    std::ifstream f(toPath(path), std::ios::binary);
    if (!f) return std::nullopt;
    Bytes data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    auto s = state::machineOfFile(path) == MachineKind::Nes ? state::nesSummary(data) : state::summary(data);
    if (!s) return std::nullopt;
    StateEntry e;
    e.path = path;
    e.kind = kind(path);
    e.date = s->created;
    if (e.date <= 0) {
        std::error_code ec;
        auto ft = fs::last_write_time(toPath(path), ec);
        if (!ec) {
            auto sys = std::chrono::system_clock::now() + (ft - fs::file_time_type::clock::now());
            e.date = int64_t(std::chrono::duration_cast<std::chrono::seconds>(sys.time_since_epoch()).count());
        }
    }
    e.summary = std::move(*s);
    return e;
}

static std::vector<std::string> listStateFiles(const std::string& dir) {
    std::vector<std::string> out;
    std::error_code ec;
    for (fs::directory_iterator it(toPath(dir), ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        std::string p = fromPath(it->path());
        if (state::machineOfFile(p)) out.push_back(p);
    }
    return out;
}

std::vector<StateEntry> StateStore::entries() const {
    std::vector<StateEntry> out;
    for (const auto& p : listStateFiles(dir_))
        if (auto e = entry(p)) out.push_back(std::move(*e));
    std::stable_sort(out.begin(), out.end(), [](const StateEntry& a, const StateEntry& b) {
        return a.date != b.date ? a.date > b.date : a.path < b.path;
    });
    return out;
}

bool StateStore::hasQuickState(MachineKind machine) const {
    for (const auto& p : listStateFiles(dir_))
        if (kind(p) == StateEntry::Kind::Quick && state::machineOfFile(p) == machine) return true;
    return false;
}

std::optional<StateEntry> StateStore::quickLoadTarget(const std::string& program, MachineKind machine) const {
    if (!program.empty()) {
        std::string p = quickPath(program, machine);
        std::error_code ec;
        if (fs::exists(toPath(p), ec))
            if (auto e = entry(p)) return e;
    }
    for (auto& e : entries())
        if (e.kind == StateEntry::Kind::Quick && e.summary.machine == machine) return std::move(e);
    return std::nullopt;
}

std::string StateStore::write(const Bytes& data, const std::string& path) {
    std::error_code ec;
    fs::path p = toPath(path);
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
    if (ec) return ec.message();
    fs::path tmp = p;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return "Could not create " + fromPath(tmp);
        f.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
        f.flush();
        if (!f) { f.close(); fs::remove(tmp, ec); return "Could not write " + fromPath(tmp); }
    }
    fs::rename(tmp, p, ec);   // replaces an existing file (MoveFileEx on Windows)
    if (ec) { std::error_code e2; fs::remove(tmp, e2); return ec.message(); }
    return {};
}

}  // namespace zx
