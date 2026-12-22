// The logic of Machine > NES Controls (port of UI/NESControlsWindow.swift without its views, which are
// in ui/NesControlsWindow.cpp): click a field, press the key or gamepad button it should have.
#pragma once
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "input/NesControls.h"

namespace zx {

class NesControlsEditor {
public:
    enum class Device { Keyboard, Gamepad };
    struct Field {
        Device device;
        NesControls::Slot slot;
        bool operator==(const Field& o) const { return device == o.device && slot == o.slot; }
    };
    // The order of the rows, and of "Set All".
    static constexpr NesButton kOrder[8] = {NesButton::Up, NesButton::Down, NesButton::Left, NesButton::Right,
                                            NesButton::A, NesButton::B, NesButton::Select, NesButton::Start};

    NesControls controls;
    std::function<void(const NesControls&)> onChange;
    std::function<std::string(int)> keyName;   // name of a scancode
    bool padConnected = false;

    const std::optional<Field>& waiting() const { return waiting_; }   // the field that waits for a key or button
    const std::string& hint() const { return hint_; }
    std::string title(const Field& f) const;                           // "Press..." while waiting, "-" if none

    void click(const Field& f);        // waits for the field, or stops waiting for it
    void wait(const Field& f, const std::string& note = "");
    void setAll(int player, Device d);
    void useDefaults();
    void stop();                       // also when the window is closed or loses the focus

    // A key went down. True if it was used up here (always while something is being chosen).
    bool keyPressed(int scancode);
    // The state of all gamepads. True while a gamepad button is being chosen; any gamepad will do.
    bool padsChanged(const std::vector<PadMask>& pads);

private:
    std::string name(const Field& f) const;
    void assigned(const Field& f, const std::optional<NesControls::Slot>& tookFrom);
    std::optional<Field> waiting_;
    bool settingAll_ = false;
    std::vector<PadMask> pads_;
    std::string hint_ = kIdleHint;
    static constexpr const char* kIdleHint =
        "Click a field to change it. Tab (warp speed), Esc, Caps Lock, F1-F12 and the Windows key cannot be used as keys.";
};

}  // namespace zx
