// Input, settings, looks per machine and skins (ports of NESInputTests, MachineDisplayTests, SkinTests,
// FrameBlendTests, PadMappingTests and the kernel test of NESCompositeTests). No window.
#include <doctest/doctest.h>

#include <SDL3/SDL_scancode.h>

#include <algorithm>
#include <cmath>
#include <set>

#include "input/InputManager.h"
#include "input/NesControlsEditor.h"
#include "platform/Paths.h"
#include "platform/Png.h"
#include "settings/DisplayProfiles.h"
#include "settings/MachineDisplay.h"
#include "settings/Skin.h"
#include "video/FrameBlend.h"
#include "video/NesComposite.h"

using namespace zx;
using Slot = NesControls::Slot;
using B = NesButton;

namespace {
constexpr uint8_t A = nesBit(B::A), Bb = nesBit(B::B), SELECT = nesBit(B::Select), START = nesBit(B::Start), UP = nesBit(B::Up),
                  DOWN = nesBit(B::Down), LEFT = nesBit(B::Left), RIGHT = nesBit(B::Right);
using Ports = std::pair<uint8_t, uint8_t>;
std::vector<Skin> skins() { return loadSkins(std::string(ZX_SOURCE_DIR) + "/Sources/ZXSim/Resources/Skins/"); }
}  // namespace

// ---- NES controls -------------------------------------------------------------------------------------

TEST_CASE("the standard NES controls") {
    const NesControls c;
    const std::pair<int, uint8_t> expected[] = {{SDL_SCANCODE_UP, UP}, {SDL_SCANCODE_DOWN, DOWN}, {SDL_SCANCODE_LEFT, LEFT},
        {SDL_SCANCODE_RIGHT, RIGHT}, {SDL_SCANCODE_X, A}, {SDL_SCANCODE_Z, Bb}, {SDL_SCANCODE_RETURN, START}, {SDL_SCANCODE_RSHIFT, SELECT}};
    for (auto [k, b] : expected) CHECK(c.buttons(std::set<int>{k}) == Ports{b, 0});
    for (int k : {int(SDL_SCANCODE_LSHIFT), int(SDL_SCANCODE_TAB), int(SDL_SCANCODE_A), int(SDL_SCANCODE_SPACE), -1}) CHECK_FALSE(c.slotOfKey(k));
    for (int player : {0, 1}) {
        CHECK(c.buttons(pad::south, player) == A);
        CHECK(c.buttons(pad::north, player) == A);
        CHECK(c.buttons(pad::west, player) == Bb);
        CHECK(c.buttons(pad::east, player) == Bb);
        CHECK(c.buttons(pad::menu, player) == START);
        CHECK(c.buttons(pad::options, player) == SELECT);
        CHECK(c.buttons(PadMask(pad::up | pad::left), player) == (UP | LEFT));
        CHECK(c.buttons(PadMask(pad::leftShoulder | pad::rightTrigger), player) == 0);
    }
}

TEST_CASE("redefined keys are never shared") {
    NesControls c;
    CHECK_FALSE(c.assignKey(SDL_SCANCODE_W, {0, B::Up}));
    CHECK(c.buttons(std::set<int>{SDL_SCANCODE_W, SDL_SCANCODE_UP}) == Ports{UP, 0});
    CHECK_FALSE(c.slotOfKey(SDL_SCANCODE_UP));
    CHECK(c.assignKey(SDL_SCANCODE_Z, {0, B::A}) == Slot{0, B::B});   // B had Z
    CHECK(c.key({0, B::B}) == int(SDL_SCANCODE_X));                    // and takes the old key of A
    CHECK_FALSE(c.assignKey(SDL_SCANCODE_Z, {0, B::A}));
    for (int k : {int(SDL_SCANCODE_TAB), int(SDL_SCANCODE_ESCAPE), int(SDL_SCANCODE_LGUI), int(SDL_SCANCODE_CAPSLOCK),
                  int(SDL_SCANCODE_F5), 5000, -1}) c.assignKey(k, {0, B::A});
    CHECK(c.key({0, B::A}) == int(SDL_SCANCODE_Z));
    CHECK_FALSE(c.key({1, B::A}));                                     // player 2 starts without keys
    CHECK_FALSE(c.assignKey(SDL_SCANCODE_K, {1, B::A}));
    CHECK(c.buttons(std::set<int>{SDL_SCANCODE_K, SDL_SCANCODE_Z}) == Ports{A, A});
    CHECK(c.assignKey(SDL_SCANCODE_RETURN, {1, B::Start}) == Slot{0, B::Start});
    CHECK_FALSE(c.key({0, B::Start}));                                 // player 2 had no key to give back
}

TEST_CASE("redefined gamepad buttons") {
    NesControls c;
    CHECK_FALSE(c.assignPad(pad::east, {0, B::A}));                    // B still has the left button
    CHECK(c.pad({0, B::A}) == pad::east);
    CHECK(c.pad({0, B::B}) == pad::west);
    CHECK(c.assignPad(pad::west, {0, B::A}) == Slot{0, B::B});
    CHECK(c.pad({0, B::B}) == pad::east);
    CHECK_FALSE(c.assignPad(pad::rightTrigger, {0, B::Select}));
    CHECK_FALSE(c.assignPad(pad::rightTrigger, {0, B::Select}));
    const PadMask held = PadMask(pad::rightTrigger | pad::options | pad::south);
    CHECK(c.buttons(held, 0) == SELECT);
    CHECK(c.buttons(held, 1) == (SELECT | A));
    c.assignPad(PadMask(pad::up | pad::down), {0, B::A});
    c.assignPad(0, {0, B::A});
    CHECK(c.pad({0, B::A}) == pad::west);                              // exactly one button is taken
}

TEST_CASE("controls are stored with the preferences") {
    AppPrefs p;
    p.muted = true;
    p.swapControllers = true;
    p.skin = "hologram";
    p.nesControls.assignKey(SDL_SCANCODE_K, {1, B::A});
    p.nesControls.assignPad(pad::leftShoulder, {1, B::B});
    CHECK(prefsFromText(prefsToText(p)) == p);
    CHECK_FALSE(prefsFromText("{}").swapControllers);
    CHECK(prefsFromText("{}").skin == "");
    const std::string none = "-1,-1,-1,-1,-1,-1,-1,-1";
    for (const std::string& bad : std::vector<std::string>{"\"x\"", "null", "[]", "{}", R"({"scancodes":[1,2],"pads":[1]})",
             R"({"scancodes":[4,4,5,6,7,8,9,10,)" + none + "]}", R"({"scancodes":[43,4,5,6,7,8,9,10,)" + none + "]}",
             R"({"pads":[1,2,4,8,16,32,64,64,1,2,4,8,16,32,64,128]})", R"({"pads":[0,2,4,8,16,32,64,128,1,2,4,8,16,32,64,128]})",
             R"({"pads":[16384,2,4,8,16,32,64,128,1,2,4,8,16,32,64,128]})"}) {
        CAPTURE(bad);
        const AppPrefs q = prefsFromText(R"({"muted":true,"nesControls":)" + bad + "}");
        CHECK(q.nesControls == NesControls());
        CHECK(q.muted);                                                // the other preferences survive
    }
}

TEST_CASE("controller ports and opposite directions") {
    CHECK(nesinput::filterOpposites(UP | DOWN | A) == A);
    CHECK(nesinput::filterOpposites(LEFT | RIGHT | UP) == UP);
    NesControls c;
    auto ports = [&](std::set<int> k, std::vector<PadMask> p, bool swapped = false) { return nesinput::ports(k, p, swapped, c); };
    CHECK(ports({SDL_SCANCODE_Z}, {pad::south, pad::west, pad::menu}) == Ports{A | Bb, Bb});
    CHECK(ports({SDL_SCANCODE_RETURN}, {pad::south, pad::west}, true) == Ports{START | Bb, A});
    CHECK(ports({}, {pad::south}, true) == Ports{0, A});               // one pad and the keyboard can be two players
    CHECK(ports({SDL_SCANCODE_LEFT}, {pad::right}) == Ports{0, 0});    // opposites are filtered after combining
    c.assignPad(pad::rightShoulder, {1, B::A});
    CHECK(ports({}, {PadMask(pad::rightShoulder | pad::south), pad::rightShoulder}) == Ports{A, A});
    CHECK(ports({}, {pad::rightShoulder, 0}, true) == Ports{0, A});    // the choice stays with the player
}

TEST_CASE("gamepads as a Kempston joystick") {
    CHECK(pad::kempston({0}) == 0);
    CHECK(pad::kempston({pad::right}) == KeyMap::kRight);
    CHECK(pad::kempston({pad::left}) == KeyMap::kLeft);
    CHECK(pad::kempston({pad::down}) == KeyMap::kDown);
    CHECK(pad::kempston({pad::up}) == KeyMap::kUp);
    for (PadMask b : {pad::south, pad::east, pad::west, pad::north, pad::leftShoulder, pad::rightShoulder, pad::rightTrigger})
        CHECK(pad::kempston({b}) == KeyMap::kFire);
    for (PadMask b : {pad::menu, pad::options, pad::leftTrigger}) CHECK(pad::kempston({b}) == 0);
    CHECK(pad::kempston({PadMask(pad::up | pad::south), pad::left, 0}) == (KeyMap::kUp | KeyMap::kLeft | KeyMap::kFire));
    PadMask all = 0;
    for (const pad::Named& n : pad::named()) all |= n.button;
    CHECK(all == pad::all);
}

namespace {
struct InputLog {
    InputManager in;
    std::vector<std::string> sent;
    InputLog() {
        in.send = [this](EmuCommand c) {
            auto s = [](int v) { return std::to_string(v); };
            sent.push_back(std::visit(Overloaded{
                [&](cmd::NesPads& p) { return "pads " + s(p.p1) + " " + s(p.p2); },
                [&](cmd::ReleaseAllKeys&) { return std::string("release"); },
                [&](cmd::Kempston& k) { return "kempston " + s(k.state); },
                [&](cmd::Key& k) { return "key " + s(k.row) + " " + s(k.bit) + (k.pressed ? " down" : " up"); },
                [](auto&) { return std::string("?"); }}, c));
        };
    }
    std::vector<std::string> take() { auto v = std::move(sent); sent.clear(); return v; }
};
using Log = std::vector<std::string>;
}  // namespace

TEST_CASE("the input manager feeds the active machine and releases on a switch") {
    InputLog l;
    l.in.keyDown(SDL_SCANCODE_X, false);
    CHECK(l.take() == Log{"key 0 2 down"});
    l.in.setMachine(MachineKind::Nes);
    CHECK(l.take() == Log{"release", "kempston 0"});
    l.in.keyDown(SDL_SCANCODE_X, false);
    CHECK(l.take() == Log{"pads 1 0"});
    l.in.setGamepads({0, pad::menu});
    CHECK(l.take() == Log{"pads 1 8"});
    l.in.setSwapControllers(true);
    CHECK(l.take() == Log{"pads 9 0"});
    l.in.setMachine(MachineKind::Spectrum);
    CHECK(l.take() == Log{"pads 0 0"});
}

TEST_CASE("the input manager uses the redefined controls") {
    InputLog l;
    l.in.setMachine(MachineKind::Nes);
    l.take();
    l.in.keyDown(SDL_SCANCODE_X, false);
    NesControls c;
    c.assignKey(SDL_SCANCODE_LALT, {0, B::A});
    c.assignKey(SDL_SCANCODE_SPACE, {1, B::Select});
    c.assignPad(pad::leftTrigger, {1, B::B});
    l.in.setNesControls(c);
    CHECK(l.take() == Log{"pads 1 0", "pads 0 0"});                    // a held key is let go
    l.in.keyDown(SDL_SCANCODE_X, false);
    CHECK(l.take().empty());
    l.in.keyDown(SDL_SCANCODE_LALT, false);
    l.in.keyDown(SDL_SCANCODE_SPACE, false);
    l.in.keyUp(SDL_SCANCODE_LALT);
    l.in.setGamepads({0, pad::leftTrigger});
    l.in.keyUp(SDL_SCANCODE_SPACE);
    CHECK(l.take() == Log{"pads 1 0", "pads 1 4", "pads 0 4", "pads 0 6", "pads 0 2"});
}

TEST_CASE("the NES Controls window") {
    NesControlsEditor w;
    NesControls stored;
    using D = NesControlsEditor::Device;
    using Field = NesControlsEditor::Field;
    w.onChange = [&](const NesControls& c) { stored = c; };
    CHECK_FALSE(w.keyPressed(SDL_SCANCODE_W));
    CHECK_FALSE(w.padsChanged({pad::north}));                          // the gamepad plays while nothing is being chosen
    CHECK(stored == NesControls());

    const Field start{D::Keyboard, {0, B::Start}};
    w.click(start);
    CHECK(w.title(start) == "Press...");
    CHECK(w.keyPressed(SDL_SCANCODE_TAB));                             // refused, and the window still waits
    CHECK(w.waiting() == start);
    CHECK_FALSE(w.padsChanged({pad::south}));                          // a gamepad button is not a key
    CHECK(w.keyPressed(SDL_SCANCODE_LCTRL));
    CHECK(stored.key(start.slot) == int(SDL_SCANCODE_LCTRL));
    CHECK_FALSE(w.waiting());

    const Field a2{D::Gamepad, {1, B::A}};
    w.click(a2);
    CHECK(w.keyPressed(SDL_SCANCODE_K));
    CHECK(w.padsChanged({pad::south}));                                // held since before the click
    CHECK(w.waiting() == a2);
    CHECK(w.padsChanged({pad::south, pad::rightShoulder}));
    CHECK(stored.pad(a2.slot) == pad::rightShoulder);
    w.click(a2);
    CHECK(w.keyPressed(SDL_SCANCODE_ESCAPE));
    CHECK_FALSE(w.waiting());
    CHECK(stored.pad(a2.slot) == pad::rightShoulder);

    w.setAll(1, D::Keyboard);
    const SDL_Scancode keys[8] = {SDL_SCANCODE_W, SDL_SCANCODE_S, SDL_SCANCODE_A, SDL_SCANCODE_D,
                                  SDL_SCANCODE_K, SDL_SCANCODE_J, SDL_SCANCODE_SPACE, SDL_SCANCODE_RETURN};
    for (SDL_Scancode k : keys) w.keyPressed(k);
    for (int i = 0; i < 8; ++i) CHECK(stored.key({1, NesControlsEditor::kOrder[i]}) == int(keys[i]));
    CHECK_FALSE(w.waiting());
    w.setAll(0, D::Gamepad);
    const PadMask buttons[8] = {pad::up, pad::down, pad::left, pad::right, pad::east, pad::south, pad::leftShoulder, pad::rightShoulder};
    for (PadMask b : buttons) { w.padsChanged({b}); w.padsChanged({0}); }
    for (int i = 0; i < 8; ++i) CHECK(stored.pad({0, NesControlsEditor::kOrder[i]}) == buttons[i]);
    CHECK_FALSE(w.waiting());
    w.useDefaults();
    CHECK(stored == NesControls());
}

// ---- looks ---------------------------------------------------------------------------------------------

TEST_CASE("the NES's look") {
    const MachineDisplay def = MachineDisplay::nesDefault();
    CHECK(def.crt == CRTSettings::make(Preset::Pal, MachineKind::Nes));
    CHECK((def.glare && def.aspectCorrection && def.frameBlending));
    CHECK_FALSE(def.cropOverscan);
    MachineDisplay a = def, b = def;
    a.glare = false; a.frameBlending = false; a.skin = "silver-flat"; a.cropOverscan = false;
    nesDisplayFromText(nesDisplayToText(a), b);
    CHECK_FALSE(b.glare); CHECK(b.aspectCorrection); CHECK_FALSE(b.frameBlending);
    CHECK(b.skin == "silver-flat");
    CHECK(b.cropOverscan == false);
    b = def;
    nesDisplayFromText("junk", b);
    nesDisplayFromText(R"({"glare":"x","skin":7})", b);
    CHECK(b.glare); CHECK(b.skin == "");

    CHECK(MachineDisplay::cropLines(std::nullopt, false) == 8);
    CHECK(MachineDisplay::cropLines(std::nullopt, true) == 0);
    CHECK(MachineDisplay::cropLines(true, true) == 8);
    CHECK(MachineDisplay::cropLines(false, false) == 0);
}

TEST_CASE("prefs.json always holds the Spectrum's display options") {
    AppPrefs live;
    live.glare = false; live.skin = "vga-monitor"; live.windowScale = 4;
    MachineDisplay parked;
    parked.skin = "rgb-monitor"; parked.aspectCorrection = false;
    CHECK(sharedPrefs(live, MachineKind::Spectrum, parked) == live);
    const AppPrefs p = sharedPrefs(live, MachineKind::Nes, parked);
    CHECK(p.glare); CHECK_FALSE(p.aspectCorrection);
    CHECK(p.skin == "rgb-monitor");
    CHECK(p.windowScale == 4);                                         // shared
}

TEST_CASE("profiles: skin, dot crawl, one active profile per machine") {
    DisplayProfileLibrary lib;
    DisplayLook look;
    look.skin = "vga-monitor"; look.crt.dotCrawl = 3;
    const std::string a = lib.add("Desk", look).id;
    CHECK_FALSE(lib.isModified(lib.profiles[0].look));
    DisplayLook other = lib.profiles[0].look;
    other.skin.clear();
    CHECK(lib.isModified(other));
    const std::string b = lib.add("For the NES", other).id;
    ActiveProfiles active;
    DisplayProfileLibrary back = profilesFromText(profilesToText(lib, {a, b}), active);
    CHECK(back.profiles.size() == 2);
    CHECK(active.spectrum == a);
    CHECK(active.nes == b);
    CHECK(back.profiles[0].look.skin == "vga-monitor");

    DisplayProfileFile f, g;
    f.name = "N"; f.look = look;
    CHECK(DisplayProfileFile::decode(f.encoded(), g) == "");
    CHECK(g.look.crt.dotCrawl == 1);                                   // clamped
    CHECK(g.look.skin == "vga-monitor");
    auto decode = [&](const std::string& l) {
        DisplayProfileFile x;
        CHECK(DisplayProfileFile::decode(R"({"format":"zxsim-display-profile","look":)" + l + "}", x) == "");
        return x.look;
    };
    CHECK(decode(R"({"crt":{"scanlines":0.4}})").crt.dotCrawl == CRTSettings().dotCrawl);
    CHECK(decode(R"({"glare":true})").skin == "");
    CHECK(decode(R"({"skin":"hologram"})").skin == "hologram");        // of a future version: the id is kept
    CHECK(decode(R"({"skin":7})").skin == "");
    CHECK(DisplayProfileLibrary::isReserved("ntsc tv"));
}

TEST_CASE("preset titles follow the television of the machine") {
    CHECK(std::string(presetTitle(Preset::Pal, MachineKind::Spectrum, false)) == "PAL TV");
    CHECK(std::string(presetTitle(Preset::Pal, MachineKind::Nes, false)) == "NTSC TV");
    CHECK(std::string(presetTitle(Preset::Pal, MachineKind::Nes, true)) == "PAL TV");
}

// ---- skins ---------------------------------------------------------------------------------------------

TEST_CASE("every bundled skin matches its image") {
    const std::vector<Skin> all = skins();
    CHECK(all.size() == 10);
    std::set<std::string> ids, titles;
    for (const Skin& s : all) {
        CAPTURE(s.id);
        ids.insert(s.id); titles.insert(s.title);
        paths::Bytes file;
        std::vector<uint8_t> px;
        int w = 0, h = 0;
        REQUIRE(paths::readFile(s.path, file));
        REQUIRE(decodePngRgba(file, w, h, px));
        CHECK(float(w) == s.size.w);
        CHECK(float(h) == s.size.h);
        auto alpha = [&](float x, float y) { return int(px[(size_t(y) * size_t(w) + size_t(x)) * 4 + 3]); };
        const Skin::Rect o = s.opening;
        const float cx = o.x + o.w / 2, cy = o.y + o.h / 2;
        CHECK(alpha(cx, cy) == 0);                                     // the glass is clear
        CHECK(alpha(o.x - 3, cy) == 255);                              // and the frame around it solid
        CHECK(alpha(o.x + o.w + 3, cy) == 255);
        CHECK(alpha(cx, o.y - 3) == 255);
        CHECK(alpha(cx, o.y + o.h + 3) == 255);
    }
    CHECK(ids.size() == all.size());
    CHECK(titles.size() == all.size());
}

TEST_CASE("the layout fits the picture into the glass") {
    for (const Skin& s : skins()) {
        CAPTURE(s.id);
        const Skin::Size picture{742, 592}, size = s.frameSize(picture);
        const Skin::Layout l = s.layout(size);
        CHECK(std::abs(l.frame.w - size.w) < 0.1f);
        CHECK(std::abs(l.frame.h - size.h) < 0.1f);
        CHECK(l.glass.w >= picture.w - 0.1f);
        CHECK(l.glass.h >= picture.h - 0.1f);
        CHECK(std::min(l.glass.w - picture.w, l.glass.h - picture.h) < 0.1f);   // it touches two sides
        const Skin::Rect wide = s.layout({4000, 1000}).frame;
        CHECK(std::abs(wide.h - 1000) < 0.1f);
        CHECK(std::abs(wide.x - (4000 - wide.w) / 2) < 0.1f);
    }
    CHECK(loadSkins("no/such/folder/").empty());
}

// ---- video logic -----------------------------------------------------------------------------------------

TEST_CASE("frames are blended unless the display rate is near a multiple") {
    const double zxHz = 1 / FrameFormat::spectrum().frameSeconds;
    for (bool was : {true, false}) {
        for (double hz : {60.0, 120.0, 59.94, 144.0, 75.0}) CHECK(FrameBlend::shouldBlend(hz, zxHz, was));
        for (double hz : {60.0, 120.0, 59.94, 180.0, 240.0}) CHECK_FALSE(FrameBlend::shouldBlend(hz, 60.0988, was));
    }
    CHECK_FALSE(FrameBlend::shouldBlend(100, 50.007, true));
    CHECK(FrameBlend::shouldBlend(100, 50.35, true));                  // between the two thresholds
    CHECK_FALSE(FrameBlend::shouldBlend(100, 50.35, false));
    CHECK(FrameBlend::shouldBlend(0, 50, false));
    CHECK(FrameBlend::shouldBlend(20, 60, false));
}

TEST_CASE("the composite kernels null the subcarrier and its harmonics") {
    for (int region : {1, 2})
        for (auto [luma, chroma] : {std::pair{1.5f, 0.3f}, {4.2f, 1.3f}, {7.0f, 4.0f}}) {
            const nescomposite::Kernels k = nescomposite::kernels(region, luma, chroma);
            CHECK(k.count <= nescomposite::kMaxTaps);
            for (const auto* list : {&k.lumaNotched, &k.chroma})
                for (int residue = 0; residue < 12; ++residue) {
                    double sum = 0;
                    for (size_t i = size_t(residue); i < list->size(); i += 12) sum += (*list)[i];
                    CHECK(std::abs(sum - 1.0 / 12) < 1e-6);
                }
            double total = 0;
            for (float x : k.lumaPlain) total += x;
            CHECK(std::abs(total - 1) < 1e-5);
        }
}
