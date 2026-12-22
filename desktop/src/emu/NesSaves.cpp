#include "emu/NesSaves.h"

#include <nlohmann/json.hpp>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>

#include "emu/StateCodec.h"
#include "zxarchive.h"

namespace fs = std::filesystem;

namespace zx {

namespace {

bool exists(const std::string& path) {
    std::error_code ec;
    return fs::exists(fs::u8path(path), ec);
}

bool readAll(const std::string& path, Bytes& out) {
    std::error_code ec;
    if (!fs::is_regular_file(fs::u8path(path), ec)) return false;
    std::ifstream f(fs::u8path(path), std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return !f.bad();
}

std::string crcKey(uint32_t crc) {
    char b[16];
    std::snprintf(b, sizeof b, "%08x", unsigned(crc));
    return b;
}

}  // namespace

// ---- BatteryStore -----------------------------------------------------------------------------

BatteryStore::BatteryStore(std::string directory) : dir_(std::move(directory)) {
    while (dir_.size() > 1 && (dir_.back() == '/' || dir_.back() == '\\')) dir_.pop_back();
}

BatteryStore BatteryStore::standard(const std::string& prefDir) {
    if (const char* p = std::getenv("ZXSIM_NES_SAVES_DIR"); p && *p) return BatteryStore(p);
    return BatteryStore(prefDir + "NES Saves");
}

std::string BatteryStore::path(const std::string& game, uint32_t crc32) const {
    return dir_ + "/" + StateStore::sanitize(game.empty() ? "NES" : game) + "-" + crcKey(crc32) + ".sav";
}

BatteryStore::Loaded BatteryStore::load(const std::string& path, size_t expectedSize) const {
    Loaded r;
    if (!exists(path)) return r;
    if (!readAll(path, r.data)) { r.kind = Loaded::Unusable; r.reason = "it cannot be read"; return r; }
    if (r.data.size() == expectedSize) { r.kind = Loaded::Data; return r; }
    r.actualSize = r.data.size();
    r.data.clear();
    // Moved aside under a name that is free, so that no earlier copy is lost.
    std::string dest = path + ".wrong-size.bak";
    for (int i = 2; exists(dest); ++i) dest = path + ".wrong-size-" + std::to_string(i) + ".bak";
    std::error_code ec;
    fs::rename(fs::u8path(path), fs::u8path(dest), ec);
    if (ec) { r.kind = Loaded::Unusable; r.reason = ec.message(); return r; }
    r.kind = Loaded::WrongSize;
    r.movedTo = dest;
    return r;
}

std::string BatteryStore::write(const Bytes& data, const std::string& path) { return StateStore::write(data, path); }

std::string BatteryStore::backUp(const std::string& path) {
    if (!exists(path)) return {};
    Bytes b;
    if (!readAll(path, b)) return "it cannot be read";
    return write(b, path + ".bak");
}

// ---- NesLibrary -------------------------------------------------------------------------------

using nlohmann::json;

static json loadIndex(const std::string& file) {
    Bytes b;
    if (!readAll(file, b)) return json::object();
    json j = json::parse(b.begin(), b.end(), nullptr, false);
    return j.is_object() ? j : json::object();
}

static json indexEntry(const std::string& file, uint32_t crc) {
    json j = loadIndex(file);
    auto it = j.find(crcKey(crc));
    return it != j.end() && it->is_object() ? *it : json::object();
}

static void storeEntry(const std::string& file, uint32_t crc, const json& entry) {
    json j = loadIndex(file);
    json& e = j[crcKey(crc)];
    if (e == entry) return;
    e = entry;
    const std::string s = j.dump(2, ' ', false, json::error_handler_t::replace);
    StateStore::write(Bytes(s.begin(), s.end()), file);   // losing the index only costs a question later
}

static std::string stringAt(const json& e, const char* key) {
    auto it = e.find(key);
    return it != e.end() && it->is_string() ? it->get<std::string>() : std::string();
}

NesLibrary NesLibrary::standard(const std::string& prefDir) {
    return NesLibrary(BatteryStore::standard(prefDir).directory() + "/rom-index.json");
}

NesRegionChoice NesLibrary::region(uint32_t crc) const {
    return nesRegionFromKey(stringAt(indexEntry(file_, crc), "region"));
}

void NesLibrary::setRegion(uint32_t crc, NesRegionChoice r) {
    json e = indexEntry(file_, crc);
    if (r == NesRegionChoice::Auto) e.erase("region");
    else e["region"] = nesRegionKey(r);
    storeEntry(file_, crc, e);
}

void NesLibrary::record(uint32_t crc, const std::string& path) {
    json e = indexEntry(file_, crc);
    std::error_code ec;
    const fs::path abs = fs::absolute(fs::u8path(path), ec);   // may be relative on the command line
    e["path"] = ec ? path : abs.u8string();
    storeEntry(file_, crc, e);
}

std::string NesLibrary::path(uint32_t crc) const {
    const std::string p = stringAt(indexEntry(file_, crc), "path");
    return !p.empty() && exists(p) ? p : std::string();
}

std::optional<NesLibrary::Found> NesLibrary::cartridge(uint32_t crc) const {
    const std::string p = path(crc);
    if (p.empty()) return std::nullopt;
    FileRoute r = routeFile(p);
    if (r.kind != FileRoute::NesRom) return std::nullopt;
    auto info = nesRomInfo(r.cartridge.data, r.cartridge.name);
    if (!info || info->crc32 != crc) return std::nullopt;
    r.cartridge.region = region(crc);
    return Found{std::move(r.cartridge), p};
}

// ---- Routing ----------------------------------------------------------------------------------

std::optional<ZipEntry> zipEntry(const Bytes& zip, const std::vector<const char*>& extensions) {
    char name[256] = "", err[256] = "";
    size_t len = 0;
    uint8_t* out = zx_zip_extract(zip.data(), zip.size(), extensions.data(), int(extensions.size()), name, sizeof name,
                                  err, sizeof err, &len);
    if (!out) return std::nullopt;
    ZipEntry e{Bytes(out, out + len), name};
    std::free(out);
    return e;
}

FileRoute routeFile(const std::string& path) {
    FileRoute r;
    const std::string ext = fileExtension(path);
    if (!isSupportedExtension(ext)) return r;
    if (ext == "nesstate") { r.kind = FileRoute::NesState; return r; }
    if (ext == "zxstate") { r.kind = FileRoute::SpectrumState; return r; }
    r.kind = FileRoute::Spectrum;
    if (ext != "nes" && ext != "zip") return r;
    Bytes data;
    if (!readAll(path, data)) { r.kind = FileRoute::Unreadable; return r; }
    if (ext == "nes") {
        r.kind = FileRoute::NesRom;
        r.cartridge = {std::move(data), path.substr(path.find_last_of("/\\") + 1), NesRegionChoice::Auto};
    } else if (auto e = zipEntry(data, {"nes"})) {
        r.kind = FileRoute::NesRom;
        r.cartridge = {std::move(e->data), std::move(e->name), NesRegionChoice::Auto};
    }
    return r;
}

}  // namespace zx
