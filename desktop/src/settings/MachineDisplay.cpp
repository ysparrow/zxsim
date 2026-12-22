#include "settings/MachineDisplay.h"

#include <nlohmann/json.hpp>

#include "platform/Paths.h"

namespace zx {

using nlohmann::json;

MachineDisplay MachineDisplay::nesDefault() {
    MachineDisplay d;
    d.crt = CRTSettings::make(Preset::Pal, MachineKind::Nes);
    return d;
}

static std::string nesDisplayPath() { return paths::prefDir() + "nes-display.json"; }

std::string nesDisplayToText(const MachineDisplay& l) {
    json j = {{"glare", l.glare}, {"aspectCorrection", l.aspectCorrection}, {"frameBlending", l.frameBlending}};
    if (l.cropOverscan) j["cropOverscan"] = *l.cropOverscan;
    if (!l.skin.empty()) j["skin"] = l.skin;
    return j.dump(2, ' ', false, json::error_handler_t::replace);
}

void nesDisplayFromText(const std::string& text, MachineDisplay& l) {
    const json j = json::parse(text, nullptr, false);
    if (!j.is_object()) return;
    auto flag = [&](const char* key, bool& dst) {
        auto it = j.find(key);
        if (it != j.end() && it->is_boolean()) dst = it->get<bool>();
    };
    flag("glare", l.glare);
    flag("aspectCorrection", l.aspectCorrection);
    flag("frameBlending", l.frameBlending);
    auto it = j.find("cropOverscan");
    if (it != j.end() && it->is_boolean()) l.cropOverscan = it->get<bool>();
    it = j.find("skin");
    if (it != j.end() && it->is_string()) l.skin = it->get<std::string>();
}

MachineDisplay loadNesDisplay() {
    MachineDisplay l = MachineDisplay::nesDefault();
    bool found = false;
    const CRTSettings crt = loadCrt(found, MachineKind::Nes);
    if (found) l.crt = crt;
    paths::Bytes b;
    if (paths::readFile(nesDisplayPath(), b)) nesDisplayFromText(std::string(b.begin(), b.end()), l);
    return l;
}

void saveNesDisplayOptions(const MachineDisplay& look) {
    const std::string s = nesDisplayToText(look);
    paths::writeFile(nesDisplayPath(), s.data(), s.size());
}

AppPrefs sharedPrefs(const AppPrefs& prefs, MachineKind live, const MachineDisplay& other) {
    AppPrefs p = prefs;
    if (live == MachineKind::Nes) {
        p.glare = other.glare;
        p.aspectCorrection = other.aspectCorrection;
        p.frameBlending = other.frameBlending;
        p.skin = other.skin;
    }
    return p;
}

}  // namespace zx
