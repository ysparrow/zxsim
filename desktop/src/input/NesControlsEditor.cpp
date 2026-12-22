#include "input/NesControlsEditor.h"

#include <SDL3/SDL_scancode.h>

namespace zx {

std::string NesControlsEditor::name(const Field& f) const {
    if (f.device == Device::Gamepad) return pad::name(controls.pad(f.slot));
    auto k = controls.key(f.slot);
    return k ? (keyName ? keyName(*k) : std::to_string(*k)) : "";
}

std::string NesControlsEditor::title(const Field& f) const {
    if (waiting_ == f) return "Press...";
    const std::string n = name(f);
    return n.empty() ? "-" : n;
}

void NesControlsEditor::click(const Field& f) {
    if (waiting_ == f) { stop(); return; }
    settingAll_ = false;
    wait(f);
}

void NesControlsEditor::wait(const Field& f, const std::string& note) {
    waiting_ = f;
    hint_ = note.empty() ? "" : note + " ";
    if (f.device == Device::Gamepad && !padConnected) hint_ += "No gamepad is connected yet. ";
    hint_ += std::string("Press the ") + (f.device == Device::Keyboard ? "key" : "gamepad button") + " for player " +
             std::to_string(f.slot.player + 1) + " " + nesButtonTitle(f.slot.button) + ". Esc cancels.";
}

void NesControlsEditor::setAll(int player, Device d) {
    settingAll_ = true;
    wait({d, {player, kOrder[0]}});
}

void NesControlsEditor::useDefaults() {
    controls = NesControls();
    if (onChange) onChange(controls);
    stop();
}

void NesControlsEditor::stop() {
    waiting_.reset();
    settingAll_ = false;
    hint_ = kIdleHint;
}

bool NesControlsEditor::keyPressed(int sc) {
    if (!waiting_) return false;
    if (sc == SDL_SCANCODE_ESCAPE) { stop(); return true; }
    if (waiting_->device != Device::Keyboard) return true;
    if (!NesControls::isUsable(sc)) { wait(*waiting_, "That key cannot be used."); return true; }
    const Field f = *waiting_;
    assigned(f, controls.assignKey(sc, f.slot));
    return true;
}

bool NesControlsEditor::padsChanged(const std::vector<PadMask>& now) {
    const std::vector<PadMask> old = std::move(pads_);
    pads_ = now;
    if (!waiting_ || waiting_->device != Device::Gamepad) return false;
    for (size_t i = 0; i < now.size(); ++i) {
        const PadMask fresh = PadMask(now[i] & ~(i < old.size() ? old[i] : 0));
        for (const pad::Named& n : pad::named()) {
            if (!(fresh & n.button)) continue;
            const Field f = *waiting_;
            assigned(f, controls.assignPad(n.button, f.slot));
            return true;
        }
    }
    return true;
}

void NesControlsEditor::assigned(const Field& f, const std::optional<NesControls::Slot>& other) {
    if (onChange) onChange(controls);
    std::string note;
    if (other) {
        const std::string now = name({f.device, *other});
        note = "Player " + std::to_string(other->player + 1) + " " + nesButtonTitle(other->button) + " had that and now has " +
               (now.empty() ? "none" : now) + ".";
    }
    if (settingAll_) {
        for (int i = 0; i + 1 < 8; ++i)
            if (kOrder[i] == f.slot.button) { wait({f.device, {f.slot.player, kOrder[i + 1]}}, note); return; }
    }
    stop();
    if (!note.empty()) hint_ = note;
}

}  // namespace zx
