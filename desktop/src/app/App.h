// Central coordinator (the analogue of AppModel.swift + AppDelegate.swift): owns the window, GL
// context, ImGui, emulator, audio, renderer and input, runs the main loop, and exposes the actions
// that menus and shortcuts call. Main thread only unless noted.
//
// Extending:
//  * New menu item  -> ui/Menu*.cpp (one function per menu) calling an App action.
//  * New shortcut   -> ui/Shortcuts.cpp table.
//  * New window     -> add a `show...` flag + draw function in ui/, call it from App::drawUI().
//  * New emu action -> cmd:: struct in emu/EmuTypes.h + handler in the machine's core (see there).
#pragma once
#include <SDL3/SDL.h>

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "app/DisplayModel.h"
#include "audio/AudioOut.h"
#include "emu/Emulator.h"
#include "emu/FrameMailbox.h"
#include "emu/NesSaves.h"
#include "emu/StateCodec.h"
#include "input/Gamepads.h"
#include "input/InputManager.h"
#include "input/NesControlsEditor.h"
#include "settings/Settings.h"
#include "video/Renderer.h"

namespace zx {

class App {
public:
    App();
    ~App();
    int run(int argc, char** argv);

    // ---- state read by the UI ------------------------------------------------------------
    AppPrefs prefs;
    std::vector<std::string> recent;
    EmuStatus status;
    bool menuVisible = true;        // F10
    bool showKeyboardHelp = false;  // F1 / Help menu
    bool showTapeBlocks = false;    // Tape > Block List (ui/TapeBlockWindow.cpp)
    bool showNesControls = false;   // Machine > NES Controls (ui/NesControlsWindow.cpp)
    NesControlsEditor nesEditor;
    bool showSpectrumKeyboard = false;  // F8 / Machine > Show Spectrum Keyboard (ui/KeyboardOverlay.cpp)
    bool recordArmed = false;       // Tape > Record Tape Output
    KeyMask heldMatrix = 0;         // matrix keys currently pressed (highlight on the on-screen keyboard)
    std::string tapeFile;           // the .tap/.tzx the current tape came from ("" for zip/wav/recorded/none)
    std::string diskFile[4];        // last file inserted per drive (default name for Save Disk As)
    bool trdosLoaded() const { return trdosLoaded_; }
    InputManager& input() { return input_; }
    bool paused() const { return paused_; }
    bool turbo() const { return turboToggled_ || turboHeld_; }
    bool fullscreen() const;
    bool audioStarted() const { return audio_.started(); }
    int audioSampleRate() const { return audio_.sampleRate(); }
    double displayFPS() const { return renderer_ ? renderer_->displayFPS() : 0; }
    bool uiWantsKeyboard() const;   // a menu/popup/text field is open: keys must not reach the machine
    MachineKind machine() const { return machine_; }   // the active one
    bool nes() const { return machine_ == MachineKind::Nes; }

    // ---- actions (menus / shortcuts) -------------------------------------------------------
    void post(std::function<void()> fn);                 // any thread -> main thread, next frame
    void showMessage(const std::string& title, const std::string& text);
    void confirm(const std::string& title, const std::string& text, const std::string& okLabel,
                 std::function<void()> onOk, const std::string& cancelLabel = "");

    void openFile(const std::string& path);              // loads by type (zip/tape/disk/snapshot/state/.nes)
    void openFileDialog();
    void reset();
    void setPaused(bool p);
    void toggleTurbo();
    void tapePlayStop();
    void tapeRewind();
    void ejectTape();
    void startAutoLoad();
    void toggleFullscreen();
    void setWindowScale(int scale);
    void commitPrefs();                                  // apply changed `prefs` to the machine/UI and save
    void requestQuit() { quitStep(0); }

    // The two machines (app/AppMachines.cpp)
    bool switchMachine(MachineKind kind);                // false: the Spectrum has no ROM and none was chosen
    void setNesRegion(NesRegionChoice r);
    void powerCycle();
    void openNesControls();
    std::vector<std::string> gamepadNames() const { return gamepads_.names(); }

    // Tape recording / disks (app/AppMedia.cpp)
    void toggleRecording();
    void confirmClearRecorded();
    void insertRecordedTape();
    void saveRecordedTape();                             // save dialog, .tap or .tzx
    void appendToCurrentTape();
    void tapeSeek(int block);
    void chooseDisk(int drive);                          // open dialog -> insertDisk
    void insertDisk(int drive, const std::string& path);
    void ejectDisk(int drive);
    void saveDisk(int drive);                            // save dialog, .trd
    void chooseTRDOSROM();
    void loadTRDOS(const Bytes& data);
    int gamepadCount() const { return gamepads_.count(); }
    void clearRecent();

    // Save states (app/AppStates.cpp)
    bool showStates = false;                             // States window
    bool statesReload = true;                            // the window re-reads the folder
    bool statesFocused = false;                          // States window has focus (keys must not reach the Spectrum)
    std::string program;                                 // name of the program opened last ("" = none)
    std::string toastText;
    double toastTime = -100;
    void quickSave();
    void quickLoad();
    void saveStateAs();
    void exportSnapshot();
    void loadState(const std::string& path, const std::string& message = "State loaded");
    bool hasQuickState() const { return hasQuick_; }
    bool canSave() const { return !nes() || status.nes.hasCartridge; }   // nothing to save on an empty NES
    StateStore& stateStore() { return store_; }
    void toast(const std::string& text);
    void programOpened(const std::string& fileName);

    Emulator& emu() { return *emulator_; }
    Renderer& renderer() { return *renderer_; }
    DisplayModel display{*this};                         // CRT settings + display profiles (Phase 2)
    SDL_Window* window() { return window_; }

    // ---- UI-internal (ui/Dialogs.cpp) -------------------------------------------------------
    struct Message { std::string title, text, okLabel; std::function<void()> onOk; std::string cancelLabel; };
    std::vector<Message> messages;

private:
    bool initWindow();
    bool initImGui();
    void shutdown();
    enum class RomChoice { Rom, NesOnly, Cancel };
    RomChoice promptSpectrumRom(bool atLaunch, Bytes& rom);
    bool ensureSpectrum();           // finds or asks for the ROM when the app started without one
    void sendSpectrumPrefs();
    void loadStoredTRDOS();
    void openNes(const std::string& path, NesCartridge rom);
    void openSpectrum(const std::string& path);
    std::string flushNesBattery();   // waits for the emulation thread; error message or empty
    void quitStep(int step);
    // Size of the picture (with the skin around it) in pixels at a window scale.
    Skin::Size contentSize(float scale, bool aspect) const;
    void updateGeometry();           // follows the machine, its region, the crop and the skin
    void handleEvent(const SDL_Event& e);
    void drawUI();
    void tick(double now);
    void applyPrefs(const AppPrefs* old);
    void applyWindowScale();
    void updateTurbo();
    void maybeSnapshot(bool afterUI);
    void quitNow();
    void noteOpened(const std::string& path);            // tape/disk bookkeeping after a successful open
    void restoreWindowState();
    void saveWindowStateNow();
    void initHooks();                                    // ZXSIM_TYPE / ZXSIM_SHOW (app/AppHooks.cpp)
    void runHooks();                                     // per frame: scheduled typing
    void finishHooks();                                  // at exit: ZXSIM_SAVE_RECORDED / ZXSIM_APPEND_RECORDED
    void saveDialog(const std::string& defaultName, std::function<void(std::string path, int filter)> cb,
                    bool tapeFilters);

    SDL_Window* window_ = nullptr;
    SDL_GLContext gl_ = nullptr;
    bool imguiReady_ = false;
    float density_ = 1.0f, uiScale_ = 1.0f, fontPx_ = 15.0f;
    std::string imguiIni_;
    int menuBarPx_ = 0;             // height of the menu bar in framebuffer pixels (0 when hidden)
    bool running_ = true;

    AudioOut audio_;
    FrameMailbox mailbox_;
    std::unique_ptr<Emulator> emulator_;
    std::unique_ptr<Renderer> renderer_;
    InputManager input_;
    AppPrefs applied_;
    bool appliedValid_ = false;
    MachineKind machine_ = MachineKind::Spectrum;
    bool spectrumAvailable_ = false;
    NesLibrary nesLibrary_{""};
    bool saveErrorShown_ = false;
    std::vector<float> shownGeometry_;
    bool geometryPending_ = false;   // changed in full screen
    bool paused_ = false, turboToggled_ = false, turboHeld_ = false;
    bool trdosLoaded_ = false;
    StateStore store_{""};
    bool hasQuick_ = false;
    double lastQuickCheck_ = -10;
    void stateInit();                 // after the emulator started: store, test hooks, resume offer
    void stateTick(double now);
    void autoSaveOnQuit();
    void offerResume();
    bool autoSaveEnabled() const;
    void saveStateTo(const std::string& path, MachineKind machine, const std::string& message);
    std::string programOf(MachineKind machine) const;   // slot name: for the NES the cartridge's
    void loadNesState(const std::string& path, const std::string& message);
    void sendNesState(const std::string& path, const std::string& message, std::optional<NesLibrary::Found> rom, uint32_t crc);
    void locateNesRom(const std::string& path, const std::string& message, uint32_t crc, const std::string& romName, bool again);
    void stateLoaded(const std::string& path, const std::string& message, const std::string& warning);
    double hookQuickSave_ = -1, hookQuickLoad_ = -1, hookStatesSnap_ = -1;
    std::string hookStatesPath_;
    Gamepads gamepads_;
    std::string dialogDefault_;      // keeps the save-dialog default name alive

    std::mutex postLock_;
    std::vector<std::function<void()>> posted_;
    double lastStatus_ = 0, lastDebug_ = 0, startTime_ = 0;

    // Test hooks (env): ZXSIM_SNAPSHOT / _AFTER / _UI, ZXSIM_EXIT_AFTER.
    std::string snapshotPath_;
    double snapshotAt_ = 0, exitAt_ = 0;
    bool snapshotUI_ = false, snapshotDone_ = false;
    // ZXSIM_TYPE schedule: (emulator frame, matrix row/bit, pressed)
    struct TypeEvent { uint64_t frame; int row, bit; bool pressed; };
    std::vector<TypeEvent> typeEvents_;
    size_t typeNext_ = 0;
    struct MouseEvent { uint64_t frame; float x, y; int kind; };   // kind 0 move, 1 press, 2 release
    std::vector<MouseEvent> mouseEvents_;
    size_t mouseNext_ = 0;
    std::string saveRecordedPath_;
};

}  // namespace zx
