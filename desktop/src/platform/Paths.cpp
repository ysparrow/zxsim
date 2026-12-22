#include "platform/Paths.h"

#include <SDL3/SDL.h>

#include "platform/Log.h"

namespace zx::paths {

static std::string withSep(std::string s) {
    if (!s.empty() && s.back() != '/' && s.back() != '\\') s += '/';
    return s;
}

std::string prefDir() {
    static std::string dir = [] {
        if (std::string e = getEnv("ZXSIM_PREF_DIR"); !e.empty()) return withSep(e);
        char* p = SDL_GetPrefPath("", "ZXSim");
        std::string s = p ? p : "";
        SDL_free(p);
        return s;
    }();
    return dir;
}

std::string exeDir() {
    const char* b = SDL_GetBasePath();
    return b ? std::string(b) : std::string("./");
}

bool fileExists(const std::string& path) {
    SDL_PathInfo info;
    return SDL_GetPathInfo(path.c_str(), &info) && info.type == SDL_PATHTYPE_FILE;
}

bool readFile(const std::string& path, Bytes& out) {
    size_t n = 0;
    void* d = SDL_LoadFile(path.c_str(), &n);
    if (!d) return false;
    out.assign(static_cast<uint8_t*>(d), static_cast<uint8_t*>(d) + n);
    SDL_free(d);
    return true;
}

bool writeFile(const std::string& path, const void* data, size_t len) {
    return SDL_SaveFile(path.c_str(), data, len);
}

std::string fileName(const std::string& path) {
    size_t i = path.find_last_of("/\\");
    return i == std::string::npos ? path : path.substr(i + 1);
}

std::string extensionLower(const std::string& path) {
    std::string n = fileName(path);
    size_t i = n.find_last_of('.');
    if (i == std::string::npos) return {};
    std::string e = n.substr(i + 1);
    for (char& c : e) c = (c >= 'A' && c <= 'Z') ? char(c + 32) : c;
    return e;
}

static std::string parentDir(const std::string& dir) {
    std::string d = dir;
    while (!d.empty() && (d.back() == '/' || d.back() == '\\')) d.pop_back();
    size_t i = d.find_last_of("/\\");
    if (i == std::string::npos) return {};
    return d.substr(0, i + 1);
}

// Walks up from `start`, returning the first `<dir><sub>` that satisfies exists().
template <class F>
static std::string searchUp(const std::string& start, const std::string& sub, F exists) {
    std::string d = start;
    for (int i = 0; i < 8 && !d.empty(); ++i) {
        std::string c = withSep(d) + sub;
        if (exists(c)) return c;
        d = parentDir(d);
    }
    return {};
}

std::optional<Bytes> findRom(const std::string& name) {
    std::vector<std::string> candidates;
    if (name == "48.rom") {
        std::string env = getEnv("ZXSIM_ROM");
        if (!env.empty()) candidates.push_back(env);
    }
    candidates.push_back(prefDir() + name);
    candidates.push_back(exeDir() + name);
    candidates.push_back(exeDir() + "roms/" + name);                       // installed layout (zip root)
    candidates.push_back(exeDir() + "../share/zxsim/roms/" + name);        // prefix install (Linux/macOS)
    char* cwd = SDL_GetCurrentDirectory();
    std::string cwdS = cwd ? cwd : "";
    SDL_free(cwd);
    for (const std::string& start : {exeDir(), cwdS}) {
        std::string c = searchUp(start, "roms/" + name, fileExists);
        if (!c.empty()) candidates.push_back(c);
    }
    for (const std::string& c : candidates) {
        Bytes b;
        if (readFile(c, b) && b.size() == 16384) {
            log("ROM %s: %s", name.c_str(), c.c_str());
            return b;
        }
    }
    return std::nullopt;
}

std::string storeRom(const std::string& name, const Bytes& data) {
    if (data.size() != 16384) return "The file must be exactly 16384 bytes.";
    if (prefDir().empty() || !writeFile(prefDir() + name, data.data(), data.size()))
        return "Could not store the ROM in " + prefDir();
    return {};
}

// A folder of resources, recognised by a file in it: next to the executable, in the installed layout, or
// in the source tree (searched upwards).
static std::string findDataDir(const std::string& name, const std::string& sourceDir, const std::string& marker) {
    auto usable = [&](const std::string& d) { return fileExists(d + "/" + marker); };
    std::string d = exeDir() + name;
    if (usable(d)) return d;
    d = exeDir() + "../share/zxsim/" + name;
    if (usable(d)) return d;
    char* cwd = SDL_GetCurrentDirectory();
    std::string cwdS = cwd ? cwd : "";
    SDL_free(cwd);
    for (const std::string& start : {exeDir(), cwdS}) {
        std::string c = searchUp(start, sourceDir, usable);
        if (!c.empty()) return c;
    }
    return {};
}

std::string findShaderDir() { return findDataDir("shaders", "desktop/shaders", "raw.glsl"); }
std::string findSkinDir() { return withSep(findDataDir("skins", "Sources/ZXSim/Resources/Skins", "skins.json")); }

}  // namespace zx::paths
