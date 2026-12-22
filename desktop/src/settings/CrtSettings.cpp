#include "settings/CrtSettings.h"

#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "platform/Paths.h"

namespace zx {

using nlohmann::json;

const char* presetKey(Preset p) {
    switch (p) {
        case Preset::Raw: return "raw";
        case Preset::Sharp: return "sharp";
        case Preset::Pal: return "pal";
        case Preset::Worn: return "worn";
        case Preset::Custom: return "custom";
    }
    return "custom";
}

const char* presetTitle(Preset p) {
    switch (p) {
        case Preset::Raw: return "Raw pixels";
        case Preset::Sharp: return "Sharp RGB monitor";
        case Preset::Pal: return "PAL TV";
        case Preset::Worn: return "Worn TV";
        case Preset::Custom: return "Custom";
    }
    return "Custom";
}

const char* presetTitle(Preset p, MachineKind machine, bool palRegion) {
    return p == Preset::Pal && machine == MachineKind::Nes && !palRegion ? "NTSC TV" : presetTitle(p);
}

bool presetFromKey(const std::string& s, Preset& out) {
    for (Preset p : {Preset::Raw, Preset::Sharp, Preset::Pal, Preset::Worn, Preset::Custom})
        if (s == presetKey(p)) { out = p; return true; }
    return false;
}

const char* maskTitle(MaskType m) {
    switch (m) {
        case MaskType::None: return "Off";
        case MaskType::Grille: return "Aperture grille";
        case MaskType::Shadow: return "Shadow mask";
    }
    return "";
}

const char* paletteTitle(PaletteKind k) {
    return k == PaletteKind::Ideal ? "Ideal (0xD7 / 0xFF)" : "Real ULA (approx. 0xCD / 0xFF)";
}

const std::vector<CrtLimit>& crtLimits() {
    static const std::vector<CrtLimit> v = {
        {"chromaBandwidthMHz", &CRTSettings::chromaBandwidthMHz, 0.3f, 4.0f},
        {"lumaBandwidthMHz", &CRTSettings::lumaBandwidthMHz, 1.5f, 7.0f},
        {"delayLine", &CRTSettings::delayLine, 0, 1},
        {"dotCrawl", &CRTSettings::dotCrawl, 0, 1},
        {"saturation", &CRTSettings::saturation, 0, 1.6f},
        {"phosphorDecay", &CRTSettings::phosphorDecay, 0, 0.9f},
        {"scanlines", &CRTSettings::scanlines, 0, 1},
        {"beamMin", &CRTSettings::beamMin, 0.15f, 0.7f},
        {"beamMax", &CRTSettings::beamMax, 0.15f, 0.8f},
        {"hSpot", &CRTSettings::hSpot, 0.15f, 1.0f},
        {"maskStrength", &CRTSettings::maskStrength, 0, 1},
        {"maskScale", &CRTSettings::maskScale, 0.5f, 4},
        {"bloom", &CRTSettings::bloom, 0, 1},
        {"bloomRadius", &CRTSettings::bloomRadius, 0.5f, 4},
        {"curvature", &CRTSettings::curvature, 0, 0.4f},
        {"corner", &CRTSettings::corner, 0, 0.3f},
        {"vignette", &CRTSettings::vignette, 0, 1},
        {"noise", &CRTSettings::noise, 0, 1},
        {"jitter", &CRTSettings::jitter, 0, 1.5f},
        {"hum", &CRTSettings::hum, 0, 1},
        {"crtGamma", &CRTSettings::crtGamma, 1.6f, 3.0f},
        {"brightness", &CRTSettings::brightness, 0.4f, 1.8f},
    };
    return v;
}

const CrtLimit* crtLimit(float CRTSettings::*field) {
    for (const CrtLimit& l : crtLimits())
        if (l.field == field) return &l;
    return nullptr;
}

bool CRTSettings::operator==(const CRTSettings& o) const {
    if (preset != o.preset || palette != o.palette || palEnabled != o.palEnabled || maskType != o.maskType) return false;
    for (const CrtLimit& l : crtLimits())
        if (this->*(l.field) != o.*(l.field)) return false;
    return true;
}

bool CRTSettings::sameLook(const CRTSettings& o) const {
    CRTSettings a = *this, b = o;
    a.preset = b.preset = Preset::Custom;
    return a == b;
}

CRTSettings CRTSettings::sanitized() const {
    CRTSettings s = *this;
    const CRTSettings d;
    for (const CrtLimit& l : crtLimits()) {
        float x = s.*(l.field);
        s.*(l.field) = std::isfinite(x) ? std::fmin(std::fmax(x, l.lo), l.hi) : d.*(l.field);
    }
    return s;
}

// The NES presets. Its picture has 240 lines instead of 296 and wider dots, so scanlines are larger on
// screen and are kept gentler; Pal is the television of the NES's region.
static void adaptToNes(CRTSettings& s) {
    switch (s.preset) {
        case Preset::Raw:
        case Preset::Custom: break;
        case Preset::Sharp:
            s.scanlines = 0.45f; s.beamMin = 0.34f; s.beamMax = 0.50f; s.hSpot = 0.28f;
            s.brightness = 1.1f;
            break;
        case Preset::Pal:
            s.lumaBandwidthMHz = 4.2f; s.chromaBandwidthMHz = 1.3f;
            s.phosphorDecay = 0.30f; s.scanlines = 0.70f; s.beamMin = 0.31f; s.beamMax = 0.50f; s.hSpot = 0.32f;
            s.bloom = 0.12f;
            s.maskStrength = 0.22f; s.brightness = 1.12f;
            break;
        case Preset::Worn:
            s.lumaBandwidthMHz = 3.0f; s.chromaBandwidthMHz = 0.9f; s.dotCrawl = 0.85f;
            s.scanlines = 0.65f; s.beamMin = 0.36f; s.beamMax = 0.62f; s.hSpot = 0.48f; s.brightness = 1.12f;
            break;
    }
}

CRTSettings CRTSettings::make(Preset p, MachineKind machine) {
    CRTSettings s;
    s.preset = p;
    switch (p) {
        case Preset::Raw:
        case Preset::Custom:
            s.palEnabled = false; s.phosphorDecay = 0; s.scanlines = 0; s.maskType = MaskType::None;
            s.bloom = 0; s.curvature = 0; s.corner = 0; s.vignette = 0; s.hSpot = 0.3f;
            break;
        case Preset::Sharp:
            s.palEnabled = false; s.phosphorDecay = 0.12f; s.scanlines = 0.55f;
            s.beamMin = 0.33f; s.beamMax = 0.48f; s.hSpot = 0.33f;
            s.maskType = MaskType::Grille; s.maskStrength = 0.2f; s.bloom = 0.08f;
            s.curvature = 0.02f; s.corner = 0.02f; s.vignette = 0.08f;
            break;
        case Preset::Pal:
            break;
        case Preset::Worn:
            s.chromaBandwidthMHz = 0.9f; s.lumaBandwidthMHz = 3.5f; s.delayLine = 0.3f;
            s.phosphorDecay = 0.45f; s.scanlines = 0.8f; s.beamMin = 0.34f; s.beamMax = 0.6f;
            s.hSpot = 0.55f; s.maskType = MaskType::Shadow; s.maskStrength = 0.4f;
            s.bloom = 0.32f; s.bloomRadius = 2.2f;
            s.curvature = 0.14f; s.corner = 0.08f; s.vignette = 0.38f;
            s.noise = 0.10f; s.jitter = 0.35f; s.hum = 0.18f; s.saturation = 0.92f;
            break;
    }
    if (machine == MachineKind::Nes) adaptToNes(s);
    return s;
}

// A float as a short decimal so the JSON stays readable (1.3 rather than 1.2999999523162842).
static double shortFloat(float f) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.7g", double(f));
    return std::strtod(buf, nullptr);
}

json crtToJson(const CRTSettings& s) {
    json j;
    j["preset"] = presetKey(s.preset);
    j["palette"] = int(s.palette);
    j["palEnabled"] = s.palEnabled;
    j["maskType"] = int(s.maskType);
    for (const CrtLimit& l : crtLimits()) j[l.key] = shortFloat(s.*(l.field));
    return j;
}

CRTSettings crtFromJson(const json& j) {
    CRTSettings s;
    if (!j.is_object()) return s;
    auto it = j.find("preset");
    if (it != j.end() && it->is_string()) presetFromKey(it->get<std::string>(), s.preset);
    it = j.find("palette");
    if (it != j.end() && it->is_number_integer()) {
        int v = it->get<int>();
        if (v == 0 || v == 1) s.palette = PaletteKind(v);
    }
    it = j.find("maskType");
    if (it != j.end() && it->is_number_integer()) {
        int v = it->get<int>();
        if (v >= 0 && v <= 2) s.maskType = MaskType(v);
    }
    it = j.find("palEnabled");
    if (it != j.end() && it->is_boolean()) s.palEnabled = it->get<bool>();
    for (const CrtLimit& l : crtLimits()) {
        it = j.find(l.key);
        if (it != j.end() && it->is_number()) s.*(l.field) = it->get<float>();
    }
    return s;
}

static std::string crtPath(MachineKind m) { return paths::prefDir() + (m == MachineKind::Nes ? "nes-crt.json" : "crt.json"); }

CRTSettings loadCrt(bool& found, MachineKind machine) {
    found = false;
    paths::Bytes b;
    if (!paths::readFile(crtPath(machine), b)) return CRTSettings();
    json j = json::parse(b.begin(), b.end(), nullptr, false);
    if (!j.is_object()) return CRTSettings();
    found = true;
    return crtFromJson(j).sanitized();
}

bool saveCrt(const CRTSettings& s, MachineKind machine) {
    std::string t = crtToJson(s).dump(2);
    return paths::writeFile(crtPath(machine), t.data(), t.size());
}

}  // namespace zx
