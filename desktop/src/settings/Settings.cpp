#include "settings/Settings.h"

#include <nlohmann/json.hpp>

#include "platform/Log.h"
#include "platform/Paths.h"

namespace zx {

using nlohmann::json;

const char* joystickTitle(JoystickMode m) {
    switch (m) {
        case JoystickMode::Keyboard: return "Arrows = cursor keys (CAPS+5/6/7/8)";
        case JoystickMode::Kempston: return "Arrows = Kempston joystick";
        case JoystickMode::Cursor: return "Arrows = Cursor joystick (5/6/7/8, fire 0)";
    }
    return "";
}

bool AppPrefs::operator==(const AppPrefs& o) const {
    return windowScale == o.windowScale && aspectCorrection == o.aspectCorrection &&
           frameBlending == o.frameBlending && showStatus == o.showStatus && fastLoad == o.fastLoad &&
           fastSave == o.fastSave && autoTape == o.autoTape && autoLoadTape == o.autoLoadTape &&
           tapeSound == o.tapeSound && muted == o.muted && joystick == o.joystick && glare == o.glare &&
           autoSaveOnQuit == o.autoSaveOnQuit &&
           skin == o.skin && swapControllers == o.swapControllers && nesControls == o.nesControls;
}

template <class T>
static void get(const json& j, const char* key, T& dst) {
    auto it = j.find(key);
    if (it == j.end()) return;
    try { dst = it->get<T>(); } catch (...) {}
}

static std::string prefsPath() { return paths::prefDir() + "prefs.json"; }

AppPrefs loadPrefs() {
    paths::Bytes b;
    if (!paths::readFile(prefsPath(), b)) return {};
    return prefsFromText(std::string(b.begin(), b.end()));
}

AppPrefs prefsFromText(const std::string& text) {
    AppPrefs p;
    json j = json::parse(text, nullptr, false);
    if (!j.is_object()) return p;
    get(j, "windowScale", p.windowScale);
    get(j, "aspectCorrection", p.aspectCorrection);
    get(j, "frameBlending", p.frameBlending);
    get(j, "showStatus", p.showStatus);
    get(j, "fastLoad", p.fastLoad);
    get(j, "fastSave", p.fastSave);
    get(j, "autoTape", p.autoTape);
    get(j, "autoLoadTape", p.autoLoadTape);
    get(j, "tapeSound", p.tapeSound);
    get(j, "muted", p.muted);
    int js = static_cast<int>(p.joystick);
    get(j, "joystick", js);
    if (js >= 0 && js <= 2) p.joystick = static_cast<JoystickMode>(js);
    get(j, "glare", p.glare);
    get(j, "skin", p.skin);
    get(j, "autoSaveOnQuit", p.autoSaveOnQuit);
    get(j, "swapControllers", p.swapControllers);
    if (auto it = j.find("nesControls"); it != j.end()) p.nesControls = NesControls::fromJson(*it);
    if (p.windowScale < 1 || p.windowScale > 6) p.windowScale = 2;
    return p;
}

std::string prefsToText(const AppPrefs& p) {
    json j = {{"windowScale", p.windowScale},       {"aspectCorrection", p.aspectCorrection},
              {"frameBlending", p.frameBlending},   {"showStatus", p.showStatus},
              {"fastLoad", p.fastLoad},             {"fastSave", p.fastSave},
              {"autoTape", p.autoTape},             {"autoLoadTape", p.autoLoadTape},
              {"tapeSound", p.tapeSound},           {"muted", p.muted},
              {"joystick", static_cast<int>(p.joystick)}, {"glare", p.glare},
              {"autoSaveOnQuit", p.autoSaveOnQuit},
              {"swapControllers", p.swapControllers}, {"nesControls", p.nesControls.toJson()}};
    if (!p.skin.empty()) j["skin"] = p.skin;
    return j.dump(2, ' ', false, json::error_handler_t::replace);
}

bool savePrefs(const AppPrefs& p) {
    const std::string s = prefsToText(p);
    return paths::writeFile(prefsPath(), s.data(), s.size());
}

std::vector<std::string> loadRecent() {
    std::vector<std::string> out;
    paths::Bytes b;
    if (!paths::readFile(paths::prefDir() + "recent.json", b)) return out;
    json j = json::parse(b.begin(), b.end(), nullptr, false);
    if (!j.is_array()) return out;
    for (const auto& e : j)
        if (e.is_string()) out.push_back(e.get<std::string>());
    return out;
}

void saveRecent(const std::vector<std::string>& files) {
    std::string s = json(files).dump(2);
    paths::writeFile(paths::prefDir() + "recent.json", s.data(), s.size());
}

void addRecent(std::vector<std::string>& files, const std::string& path, size_t maxCount) {
    for (size_t i = 0; i < files.size(); ++i)
        if (files[i] == path) { files.erase(files.begin() + i); break; }
    files.insert(files.begin(), path);
    if (files.size() > maxCount) files.resize(maxCount);
}

}  // namespace zx
