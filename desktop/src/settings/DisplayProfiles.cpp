#include "settings/DisplayProfiles.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <random>

#include "platform/Paths.h"

namespace zx {

using nlohmann::json;

// ---- DisplayLook ------------------------------------------------------------------------------

DisplayLook::DisplayLook() { crt.preset = Preset::Custom; }

DisplayLook::DisplayLook(const CRTSettings& c, bool g, bool a, bool b, const std::string& s)
    : crt(c), glare(g), aspectCorrection(a), frameBlending(b), skin(s) {
    normalize();
}

void DisplayLook::normalize() {
    crt = crt.sanitized();
    crt.preset = Preset::Custom;
}

bool DisplayLook::matches(const DisplayLook& o) const {
    return crt.sameLook(o.crt) && glare == o.glare && aspectCorrection == o.aspectCorrection &&
           frameBlending == o.frameBlending && skin == o.skin;
}

static json lookToJson(const DisplayLook& l) {
    json j = {{"crt", crtToJson(l.crt)}, {"glare", l.glare}, {"aspectCorrection", l.aspectCorrection},
              {"frameBlending", l.frameBlending}};
    if (!l.skin.empty()) j["skin"] = l.skin;
    return j;
}

static DisplayLook lookFromJson(const json& j) {
    DisplayLook l;
    if (j.is_object()) {
        auto it = j.find("crt");
        if (it != j.end()) l.crt = crtFromJson(*it);
        else l.crt = CRTSettings();   // Swift default for a missing crt is the PAL default settings
        auto b = [&](const char* k, bool& dst) {
            auto i = j.find(k);
            if (i != j.end() && i->is_boolean()) dst = i->get<bool>();
        };
        b("glare", l.glare); b("aspectCorrection", l.aspectCorrection); b("frameBlending", l.frameBlending);
        it = j.find("skin");
        if (it != j.end() && it->is_string()) l.skin = it->get<std::string>();
    }
    l.normalize();
    return l;
}

// ---- UUID -------------------------------------------------------------------------------------

std::string newUuid() {
    static std::mt19937_64 rng{std::random_device{}()};
    uint64_t a = rng(), b = rng();
    a = (a & 0xFFFFFFFFFFFF0FFFull) | 0x0000000000004000ull;   // version 4
    b = (b & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull;   // variant 1
    char buf[40];
    std::snprintf(buf, sizeof buf, "%08X-%04X-%04X-%04X-%012llX", unsigned(a >> 32), unsigned((a >> 16) & 0xFFFF),
                  unsigned(a & 0xFFFF), unsigned(b >> 48), (unsigned long long)(b & 0xFFFFFFFFFFFFull));
    return buf;
}

static bool validUuid(const std::string& s) {
    if (s.size() != 36) return false;
    for (size_t i = 0; i < 36; ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) { if (s[i] != '-') return false; }
        else if (!std::isxdigit((unsigned char)s[i])) return false;
    }
    return true;
}

static std::string upper(std::string s) {
    for (char& c : s) c = char(std::toupper((unsigned char)c));
    return s;
}

// ---- Profile / file ---------------------------------------------------------------------------

static json profileToJson(const DisplayProfile& p) { return {{"id", p.id}, {"name", p.name}, {"look", lookToJson(p.look)}}; }

static bool profileFromJson(const json& j, DisplayProfile& out) {
    if (!j.is_object()) return false;
    out.id = newUuid();
    auto it = j.find("id");
    if (it != j.end() && it->is_string() && validUuid(it->get<std::string>())) out.id = upper(it->get<std::string>());
    out.name = "Profile";
    it = j.find("name");
    if (it != j.end() && it->is_string()) out.name = it->get<std::string>();
    it = j.find("look");
    out.look = it != j.end() ? lookFromJson(*it) : DisplayLook();
    return true;
}

std::string DisplayProfileFile::encoded() const {
    json j = {{"format", kFormat}, {"version", kVersion}, {"name", name}, {"look", lookToJson(look)}};
    return j.dump(2);
}

std::string DisplayProfileFile::decode(const std::string& text, DisplayProfileFile& out) {
    json j = json::parse(text, nullptr, false);
    if (!j.is_object()) return "This file is not a ZXSim display profile.";
    auto it = j.find("format");
    if (it == j.end() || !it->is_string() || it->get<std::string>() != kFormat) return "This file is not a ZXSim display profile.";
    int version = kVersion;
    it = j.find("version");
    if (it != j.end() && it->is_number_integer()) version = it->get<int>();
    if (version > kVersion)
        return "This profile was written by a newer version of ZXSim (format " + std::to_string(version) + ").";
    out.name = "Imported";
    it = j.find("name");
    if (it != j.end() && it->is_string()) out.name = it->get<std::string>();
    it = j.find("look");
    out.look = it != j.end() ? lookFromJson(*it) : DisplayLook();
    return "";
}

// ---- Library ----------------------------------------------------------------------------------

std::string DisplayProfileLibrary::normalize(const std::string& raw) {
    size_t a = 0, b = raw.size();
    while (a < b && std::isspace((unsigned char)raw[a])) ++a;
    while (b > a && std::isspace((unsigned char)raw[b - 1])) --b;
    return raw.substr(a, b - a);
}

bool DisplayProfileLibrary::sameName(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (std::tolower((unsigned char)a[i]) != std::tolower((unsigned char)b[i])) return false;
    return true;
}

bool DisplayProfileLibrary::isReserved(const std::string& name) {
    for (Preset p : {Preset::Raw, Preset::Sharp, Preset::Pal, Preset::Worn, Preset::Custom})
        if (sameName(presetTitle(p), name) || sameName(presetTitle(p, MachineKind::Nes, false), name)) return true;
    return false;
}

const char* DisplayProfileLibrary::message(NameError e) {
    switch (e) {
        case NameError::Empty: return "Enter a name for the profile.";
        case NameError::TooLong: return "The name can have at most 60 characters.";
        case NameError::Reserved: return "This name is used by a built-in preset. Choose another name.";
        case NameError::Duplicate: return "A profile with this name already exists.";
        case NameError::None: break;
    }
    return "";
}

static size_t utf8Length(const std::string& s) {
    size_t n = 0;
    for (unsigned char c : s) if ((c & 0xC0) != 0x80) ++n;
    return n;
}

static std::string utf8Prefix(const std::string& s, size_t chars) {
    size_t n = 0, i = 0;
    for (; i < s.size(); ++i) {
        if (((unsigned char)s[i] & 0xC0) != 0x80) { if (n == chars) break; ++n; }
    }
    return s.substr(0, i);
}

DisplayProfileLibrary::Validation DisplayProfileLibrary::validate(const std::string& raw, const std::string& excluding) const {
    Validation v;
    v.name = normalize(raw);
    if (v.name.empty()) { v.error = NameError::Empty; return v; }
    if (utf8Length(v.name) > kMaxNameLength) { v.error = NameError::TooLong; return v; }
    if (isReserved(v.name)) { v.error = NameError::Reserved; return v; }
    for (const DisplayProfile& p : profiles)
        if (p.id != excluding && sameName(p.name, v.name)) { v.error = NameError::Duplicate; v.duplicateId = p.id; return v; }
    return v;
}

std::string DisplayProfileLibrary::uniqueName(const std::string& base) const {
    std::string b = normalize(base);
    if (b.empty()) b = "Profile";
    if (utf8Length(b) > kMaxNameLength) b = utf8Prefix(b, kMaxNameLength);
    if (validate(b).error == NameError::None) return b;
    for (int i = 2;; ++i) {
        std::string suffix = " " + std::to_string(i);
        std::string n = utf8Prefix(b, kMaxNameLength - suffix.size()) + suffix;
        if (validate(n).error == NameError::None) return n;
    }
}

const DisplayProfile* DisplayProfileLibrary::find(const std::string& id) const {
    if (id.empty()) return nullptr;
    for (const DisplayProfile& p : profiles)
        if (p.id == id) return &p;
    return nullptr;
}

bool DisplayProfileLibrary::isModified(const DisplayLook& current) const {
    const DisplayProfile* p = active();
    return p && !p->look.matches(current);
}

std::string DisplayProfileLibrary::title(const DisplayProfile& p, const DisplayLook& current) const {
    return p.id == activeId && isModified(current) ? p.name + " (modified)" : p.name;
}

const DisplayProfile& DisplayProfileLibrary::add(const std::string& name, const DisplayLook& look) {
    profiles.push_back({newUuid(), name, look});
    activeId = profiles.back().id;
    return profiles.back();
}

void DisplayProfileLibrary::update(const std::string& id, const DisplayLook& look) {
    for (DisplayProfile& p : profiles)
        if (p.id == id) { p.look = look; return; }
}

void DisplayProfileLibrary::rename(const std::string& id, const std::string& name) {
    for (DisplayProfile& p : profiles)
        if (p.id == id) { p.name = name; return; }
}

void DisplayProfileLibrary::remove(const std::string& id) {
    profiles.erase(std::remove_if(profiles.begin(), profiles.end(), [&](const DisplayProfile& p) { return p.id == id; }),
                   profiles.end());
    if (activeId == id) activeId.clear();
}

// ---- Persistence ------------------------------------------------------------------------------

std::string profilesToText(const DisplayProfileLibrary& lib, const ActiveProfiles& active) {
    json arr = json::array();
    for (const DisplayProfile& p : lib.profiles) arr.push_back(profileToJson(p));
    json j = {{"profiles", arr}};
    if (!active.spectrum.empty()) j["activeProfile"] = active.spectrum;
    if (!active.nes.empty()) j["activeProfileNES"] = active.nes;
    return j.dump(2, ' ', false, json::error_handler_t::replace);
}

DisplayProfileLibrary profilesFromText(const std::string& text, ActiveProfiles& active) {
    active = {};
    DisplayProfileLibrary lib;
    json j = json::parse(text, nullptr, false);
    if (!j.is_object()) return lib;
    auto it = j.find("profiles");
    if (it != j.end() && it->is_array()) {
        for (const json& e : *it) {
            DisplayProfile p;
            if (!profileFromJson(e, p)) continue;
            bool dup = false;
            for (const DisplayProfile& q : lib.profiles) dup |= q.id == p.id;
            if (!dup) lib.profiles.push_back(std::move(p));
        }
    }
    auto activeId = [&](const char* key) -> std::string {
        auto i = j.find(key);
        const std::string id = i != j.end() && i->is_string() ? upper(i->get<std::string>()) : std::string();
        return lib.find(id) ? id : std::string();
    };
    active.spectrum = activeId("activeProfile");
    active.nes = activeId("activeProfileNES");
    return lib;
}

DisplayProfileLibrary loadProfiles(ActiveProfiles& active) {
    active = {};
    paths::Bytes b;
    if (!paths::readFile(paths::prefDir() + "profiles.json", b)) return {};
    return profilesFromText(std::string(b.begin(), b.end()), active);
}

bool saveProfiles(const DisplayProfileLibrary& lib, const ActiveProfiles& active) {
    std::string s = profilesToText(lib, active);
    return paths::writeFile(paths::prefDir() + "profiles.json", s.data(), s.size());
}

}  // namespace zx
