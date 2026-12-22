// CRT pipeline settings (port of CRTSettings / Preset / MaskType in Sources/ZXSim/Settings/Settings.swift).
// JSON keys are identical to the Swift Codable output so files are shared with the Mac.
#pragma once
#include <nlohmann/json_fwd.hpp>

#include <string>
#include <vector>

#include "emu/MachineKind.h"
#include "settings/Settings.h"   // PaletteKind

namespace zx {

enum class Preset : int { Raw = 0, Sharp, Pal, Worn, Custom };
enum class MaskType : int { None = 0, Grille = 1, Shadow = 2 };

const char* presetKey(Preset p);     // "raw", "sharp", "pal", "worn", "custom"
const char* presetTitle(Preset p);   // "Raw pixels", ...
// The NES's television is that of the console's region.
const char* presetTitle(Preset p, MachineKind machine, bool palRegion);
bool presetFromKey(const std::string& s, Preset& out);
const char* maskTitle(MaskType m);
const char* paletteTitle(PaletteKind k);

struct CRTSettings {
    Preset preset = Preset::Pal;
    PaletteKind palette = PaletteKind::Ideal;
    bool palEnabled = true;
    float chromaBandwidthMHz = 1.3f;
    float lumaBandwidthMHz = 5.0f;
    float delayLine = 0.7f;
    // NES only: how much of the colour subcarrier gets into the picture's brightness
    // (0: none, as with separate luma and chroma; 1: a plain notch filter).
    float dotCrawl = 0.5f;
    float phosphorDecay = 0.30f;
    float scanlines = 0.75f;
    float beamMin = 0.30f;
    float beamMax = 0.52f;
    float hSpot = 0.42f;
    MaskType maskType = MaskType::Grille;
    float maskStrength = 0.25f;
    float maskScale = 1.0f;
    float bloom = 0.15f;
    float bloomRadius = 1.5f;
    float curvature = 0.04f;
    float corner = 0.04f;
    float vignette = 0.20f;
    float noise = 0;
    float jitter = 0;
    float hum = 0;
    float crtGamma = 2.2f;
    float saturation = 1.0f;
    float brightness = 1.0f;

    bool operator==(const CRTSettings& o) const;
    bool operator!=(const CRTSettings& o) const { return !(*this == o); }

    // The built-in preset `p` as `machine` uses it.
    static CRTSettings make(Preset p, MachineKind machine = MachineKind::Spectrum);
    CRTSettings sanitized() const;                  // clamp to slider ranges (non-finite -> default)
    bool sameLook(const CRTSettings& o) const;      // equal ignoring the preset label
};

struct CrtLimit {
    const char* key;
    float CRTSettings::*field;
    float lo, hi;
};
const std::vector<CrtLimit>& crtLimits();   // slider ranges (single source of truth)
const CrtLimit* crtLimit(float CRTSettings::*field);

// JSON (tolerant: a missing / unreadable key keeps its default).
nlohmann::json crtToJson(const CRTSettings& s);
CRTSettings crtFromJson(const nlohmann::json& j);

// <pref dir>/crt.json, for the NES nes-crt.json
CRTSettings loadCrt(bool& found, MachineKind machine = MachineKind::Spectrum);
bool saveCrt(const CRTSettings& s, MachineKind machine = MachineKind::Spectrum);

}  // namespace zx
