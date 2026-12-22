// Display profiles (port of Sources/ZXSim/Settings/DisplayProfiles.swift): a named look = the
// complete CRT settings + Screen Glare + Aspect Correction + Frame Blending + Skin. The library holds
// all the naming / "modified" rules; it has no UI or app dependencies so it can be unit-tested.
#pragma once
#include <string>
#include <vector>

#include "settings/CrtSettings.h"

namespace zx {

struct DisplayLook {
    CRTSettings crt = CRTSettings::make(Preset::Pal);   // preset label always Custom (see normalize)
    bool glare = true;
    bool aspectCorrection = true;
    bool frameBlending = true;
    std::string skin;   // see Skin.h; "": none; an id this version does not know is kept

    DisplayLook();
    DisplayLook(const CRTSettings& c, bool glare, bool aspect, bool blend, const std::string& skin = "");
    void normalize();   // clamp to slider ranges, label "custom"
    bool matches(const DisplayLook& o) const;   // equality for the "modified" state
};

struct DisplayProfile {
    std::string id;     // UUID string, upper case
    std::string name;
    DisplayLook look;
};

std::string newUuid();

struct DisplayProfileFile {
    static constexpr const char* kFormat = "zxsim-display-profile";
    static constexpr int kVersion = 1;
    std::string name;
    DisplayLook look;

    std::string encoded() const;   // pretty, sorted keys
    // Returns "" on success, else the user-facing error message.
    static std::string decode(const std::string& text, DisplayProfileFile& out);
};

class DisplayProfileLibrary {
public:
    static constexpr size_t kMaxNameLength = 60;
    enum class NameError { None, Empty, TooLong, Reserved, Duplicate };
    struct Validation {
        NameError error = NameError::None;
        std::string name;        // normalised name when valid
        std::string duplicateId; // for Duplicate
    };

    std::vector<DisplayProfile> profiles;
    std::string activeId;        // the active machine's; "" = a built-in preset or custom settings

    static std::string normalize(const std::string& raw);   // trims whitespace
    static bool sameName(const std::string& a, const std::string& b);   // case-insensitive
    static bool isReserved(const std::string& name);
    static const char* message(NameError e);

    Validation validate(const std::string& raw, const std::string& excluding = "") const;
    std::string uniqueName(const std::string& base) const;

    const DisplayProfile* find(const std::string& id) const;
    const DisplayProfile* active() const { return find(activeId); }
    bool isModified(const DisplayLook& current) const;
    std::string title(const DisplayProfile& p, const DisplayLook& current) const;   // "My TV (modified)"

    const DisplayProfile& add(const std::string& name, const DisplayLook& look);   // makes it active
    void update(const std::string& id, const DisplayLook& look);
    void rename(const std::string& id, const std::string& name);
    void remove(const std::string& id);
};

// The library is shared by the machines; which profile is active is not.
struct ActiveProfiles { std::string spectrum, nes; };

// <pref dir>/profiles.json: {"profiles": [...], "activeProfile": "UUID", "activeProfileNES": "UUID"} (same
// content as the Mac's UserDefaults keys display.profiles.v1 / display.activeProfile[.nes].v1).
// Loading leaves lib.activeId empty.
DisplayProfileLibrary loadProfiles(ActiveProfiles& active);
bool saveProfiles(const DisplayProfileLibrary& lib, const ActiveProfiles& active);

// JSON round trip of the library (used by the tests).
std::string profilesToText(const DisplayProfileLibrary& lib, const ActiveProfiles& active);
DisplayProfileLibrary profilesFromText(const std::string& text, ActiveProfiles& active);

}  // namespace zx
