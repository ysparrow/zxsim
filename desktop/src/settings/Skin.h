// A television or monitor drawn around the picture (port of Settings/Skin.swift): <skin dir>/<id>.png,
// listed in skins.json. Both are made by scripts/make-skins.swift and shared with the Mac app
// (Sources/ZXSim/Resources/Skins). Preferences and profiles store the id; one that this version does
// not know is kept there and shows no frame.
#pragma once
#include <string>
#include <vector>

namespace zx {

struct Skin {
    struct Size { float w = 0, h = 0; };
    struct Rect { float x = 0, y = 0, w = 0, h = 0; };

    std::string id, title;
    Size size;          // of the image in pixels
    Rect opening;       // the glass in the image; the image is transparent there
    std::string path;   // of the image

    // Size of the whole frame around a picture of `picture`, which just fits into the opening.
    Size frameSize(Size picture) const;
    struct Layout { Rect frame, glass; };
    // Where the frame and the glass are when the frame is centred in `area`.
    Layout layout(Size area) const;
};

std::vector<Skin> loadSkins(const std::string& dir);   // empty if there is no usable skins.json
const std::vector<Skin>& allSkins();                   // the bundled skins, in menu order
const Skin* findSkin(const std::string& id);           // null: none or unknown

}  // namespace zx
