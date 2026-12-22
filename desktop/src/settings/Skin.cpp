#include "settings/Skin.h"

#include <nlohmann/json.hpp>

#include <algorithm>

#include "platform/Log.h"
#include "platform/Paths.h"

namespace zx {

using nlohmann::json;

Skin::Size Skin::frameSize(Size p) const {
    const float k = std::max(p.w / opening.w, p.h / opening.h);
    return {size.w * k, size.h * k};
}

Skin::Layout Skin::layout(Size a) const {
    const float k = std::min(a.w / size.w, a.h / size.h);
    const float x = (a.w - size.w * k) / 2, y = (a.h - size.h * k) / 2;
    return {{x, y, size.w * k, size.h * k}, {x + opening.x * k, y + opening.y * k, opening.w * k, opening.h * k}};
}

std::vector<Skin> loadSkins(const std::string& dir) {
    std::vector<Skin> out;
    paths::Bytes b;
    if (dir.empty() || !paths::readFile(dir + "skins.json", b)) { log("skins not found"); return out; }
    const json j = json::parse(b.begin(), b.end(), nullptr, false);
    if (!j.is_array()) { log("skins.json: not a list"); return out; }
    for (const json& e : j) {
        try {
            Skin s;
            s.id = e.at("id").get<std::string>();
            s.title = e.at("title").get<std::string>();
            s.size = {e.at("width").get<float>(), e.at("height").get<float>()};
            const auto o = e.at("opening").get<std::vector<float>>();
            if (o.size() != 4 || o[2] <= 0 || o[3] <= 0 || s.size.w <= 0 || s.size.h <= 0) continue;
            s.opening = {o[0], o[1], o[2], o[3]};
            s.path = dir + s.id + ".png";
            out.push_back(std::move(s));
        } catch (const json::exception& x) { log("skins.json: %s", x.what()); }
    }
    return out;
}

const std::vector<Skin>& allSkins() {
    static const std::vector<Skin> v = loadSkins(paths::findSkinDir());
    return v;
}

const Skin* findSkin(const std::string& id) {
    if (id.empty()) return nullptr;
    for (const Skin& s : allSkins())
        if (s.id == id) return &s;
    return nullptr;
}

}  // namespace zx
