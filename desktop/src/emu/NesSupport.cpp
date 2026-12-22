#include "emu/NesSupport.h"

#include <array>
#include <mutex>

#include "emu/StateCodec.h"
#include "nesmachine.h"

namespace zx {

const char* nesRegionTitle(NesRegionChoice r) {
    switch (r) {
        case NesRegionChoice::Ntsc: return "NTSC";
        case NesRegionChoice::Pal: return "PAL";
        case NesRegionChoice::Dendy: return "Dendy";
        case NesRegionChoice::Auto: break;
    }
    return "Auto";
}

const char* nesRegionKey(NesRegionChoice r) {
    switch (r) {
        case NesRegionChoice::Ntsc: return "ntsc";
        case NesRegionChoice::Pal: return "pal";
        case NesRegionChoice::Dendy: return "dendy";
        case NesRegionChoice::Auto: break;
    }
    return "auto";
}

NesRegionChoice nesRegionFromKey(const std::string& key) {
    for (NesRegionChoice r : kNesRegionChoices)
        if (key == nesRegionKey(r)) return r;
    return NesRegionChoice::Auto;
}

std::optional<NesRomInfo> nesRomInfo(const Bytes& data, const std::string& name, std::string* error) {
    NESCartInfo ci{};
    char err[256] = "";
    if (!nes_rom_info(data.data(), data.size(), name.c_str(), &ci, err, sizeof err)) {
        if (error) *error = err;
        return std::nullopt;
    }
    return NesRomInfo{ci.crc32, NesRegionChoice(int(ci.region))};
}

std::string nesGameName(const std::string& file) {
    std::string n = file.substr(file.find_last_of("/\\") + 1);   // npos + 1 == 0
    if (n.size() > 4) {
        std::string e = n.substr(n.size() - 4);
        for (char& c : e) c = (c >= 'A' && c <= 'Z') ? char(c + 32) : c;
        if (e == ".nes") n.resize(n.size() - 4);
    }
    return n;
}

const std::vector<float>& nesPalette(int region) {
    static std::mutex lock;
    static std::array<std::vector<float>, 4> cache;
    std::lock_guard<std::mutex> g(lock);
    if (region < 1 || region > 3) region = NES_REGION_NTSC;
    std::vector<float>& c = cache[size_t(region)];
    if (c.empty()) {
        c.resize(NES_PALETTE_SIZE * 3);
        nes_palette_rgb(NESRegion(region), c.data());
    }
    return c;
}

Bytes nesPng(const uint16_t* fb, int region) {
    if (!fb) return {};
    const std::vector<float>& c = nesPalette(region);
    const size_t n = size_t(NES_SCREEN_W) * NES_SCREEN_H;
    std::vector<uint8_t> rgb(n * 3);
    for (size_t i = 0; i < n; ++i) {
        const float* p = &c[size_t(fb[i] & NES_PIXEL_MASK) * 3];
        for (int k = 0; k < 3; ++k) rgb[i * 3 + size_t(k)] = uint8_t(p[k] * 255 + 0.5f);
    }
    return state::pngRgb(rgb.data(), NES_SCREEN_W, NES_SCREEN_H);
}

}  // namespace zx
