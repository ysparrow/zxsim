#include "settings/WindowState.h"

#include <nlohmann/json.hpp>

#include "platform/Paths.h"

namespace zx {

WindowState loadWindowState() {
    WindowState s;
    paths::Bytes b;
    if (!paths::readFile(paths::prefDir() + "window.json", b)) return s;
    auto j = nlohmann::json::parse(b.begin(), b.end(), nullptr, false);
    if (!j.is_object()) return s;
    try {
        s.x = j.at("x").get<int>();
        s.y = j.at("y").get<int>();
        s.w = j.at("w").get<int>();
        s.h = j.at("h").get<int>();
        s.valid = s.w >= 100 && s.h >= 100 && s.w < 20000 && s.h < 20000;
    } catch (...) { s.valid = false; }
    return s;
}

void saveWindowState(const WindowState& s) {
    if (!s.valid) return;
    nlohmann::json j = {{"x", s.x}, {"y", s.y}, {"w", s.w}, {"h", s.h}};
    std::string t = j.dump(2);
    paths::writeFile(paths::prefDir() + "window.json", t.data(), t.size());
}

}  // namespace zx
