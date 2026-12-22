// The looks of the machines (port of Settings/MachineDisplay.swift). Each machine has its own look; the
// active machine's is in use (App::prefs, DisplayModel::crt, DisplayProfileLibrary::activeId) and the
// other one is parked in a MachineDisplay.
#pragma once
#include <optional>
#include <string>

#include "emu/MachineKind.h"
#include "settings/CrtSettings.h"
#include "settings/Settings.h"

namespace zx {

struct MachineDisplay {
    CRTSettings crt;
    bool glare = true;
    bool aspectCorrection = true;
    bool frameBlending = true;
    std::string skin;
    std::string activeProfile;           // "" = none
    std::optional<bool> cropOverscan;    // NES "Crop Overscan"; nothing = not chosen, so the region decides

    static MachineDisplay nesDefault();

    // Lines hidden at the top and at the bottom: by default 8 on NTSC, whose televisions cut them off,
    // and none on PAL and Dendy.
    static int cropLines(std::optional<bool> choice, bool palRegion) { return choice.value_or(!palRegion) ? 8 : 0; }
};

// Where they are kept. The Spectrum's are where they always were: the CRT settings in crt.json, the
// display options in prefs.json. The NES has nes-crt.json and nes-display.json. (The active profiles
// are in profiles.json, see DisplayProfiles.h.)
MachineDisplay loadNesDisplay();
void saveNesDisplayOptions(const MachineDisplay& look);
std::string nesDisplayToText(const MachineDisplay& look);
void nesDisplayFromText(const std::string& text, MachineDisplay& look);

// The preferences as written to prefs.json. `prefs` holds the display options of `live`, the machine
// whose look is in use; those in prefs.json are always the Spectrum's, taken from `other` while the
// NES is live.
AppPrefs sharedPrefs(const AppPrefs& prefs, MachineKind live, const MachineDisplay& other);

}  // namespace zx
