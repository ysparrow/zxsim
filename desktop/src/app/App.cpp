#include "app/App.h"

// Test hooks (environment variables):
//   ZXSIM_SNAPSHOT=<png> [ZXSIM_SNAPSHOT_AFTER=s] [ZXSIM_SNAPSHOT_UI=1]  write a screenshot (UI included with _UI) and exit
//   ZXSIM_EXIT_AFTER=s       quit after s seconds        ZXSIM_LOG=<file>, ZXSIM_DEBUG=1   logging
//   ZXSIM_TYPE="frame:text"  type keys from emulator frame N (zxrun --type syntax: ENTER SPACE CAPS SYMBOL, chords
//                            like SYMBOL+P, strings of characters; keys held 6 frames, 8 frames apart)
//   ZXSIM_SHOW=keyboard,blocks   open the on-screen keyboard / tape block list at start
//   ZXSIM_CLICK="frame:x:y;..."  synthetic left clicks at window points (mouse held 10 frames)
//   ZXSIM_INSERT_DISK="B:file.trd"  insert a disk at start    ZXSIM_SAVE_DISK="A:out.trd"  export a drive at exit
//   ZXSIM_RECORD_ARM=1       arm Tape > Record Tape Output at start
//   ZXSIM_SAVE_RECORDED=<f.tap|f.tzx>    at exit export the recorded blocks (format by extension)
//   ZXSIM_APPEND_RECORDED=<f.tap|f.tzx>  at exit append them to that file (same logic as Tape > Append)
//   ZXSIM_RESTORE_WINDOW=1   with the hooks above, still restore/save the remembered window geometry

#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl3.h>

#include <algorithm>
#include <cmath>

#include "platform/Log.h"
#include "platform/Paths.h"
#include "platform/Png.h"
#include "ui/Ui.h"
#include "video/GL.h"

namespace zx {

namespace {

const char* const kExtensions[] = {"tap", "tzx", "wav", "trd", "scl", "sna", "z80", "zxstate", "zip"};

bool supportedExtension(const std::string& ext) {
    for (const char* e : kExtensions)
        if (ext == e) return true;
    return false;
}

struct DialogResult {
    bool done = false;
    std::string path;
};

void SDLCALL onRomChosen(void* ud, const char* const* list, int /*filter*/) {
    auto* r = static_cast<DialogResult*>(ud);
    if (list && list[0]) r->path = list[0];
    r->done = true;
}

// Blocking "choose a ROM" dialog (used before the window exists).
bool chooseRomFile(Bytes& out) {
    DialogResult res;
    SDL_ShowOpenFileDialog(onRomChosen, &res, nullptr, nullptr, 0, nullptr, false);
    while (!res.done) { SDL_PumpEvents(); SDL_Delay(20); }
    if (res.path.empty()) return false;
    return paths::readFile(res.path, out);
}

double envDouble(const char* name, double dflt) {
    std::string v = getEnv(name);
    if (v.empty()) return dflt;
    char* end = nullptr;
    double d = std::strtod(v.c_str(), &end);
    return end == v.c_str() ? dflt : d;
}

}  // namespace

App::App() = default;
App::~App() = default;

// ---------------------------------------------------------------------------------------------
// Startup / shutdown

bool App::acquireRom(Bytes& rom) {
    if (auto r = paths::findRom("48.rom")) { rom = std::move(*r); return true; }
    if (!getEnv("ZXSIM_ALLOW_NO_ROM").empty()) {
        log("no ROM: running with a blank ROM (ZXSIM_ALLOW_NO_ROM)");
        rom.assign(16384, 0);
        return true;
    }
    const std::string msg = "ZXSim needs the 16 KB ZX Spectrum 48K ROM image (48.rom). Choose the file; it will be copied to " +
                            paths::prefDir();
    SDL_MessageBoxButtonData buttons[2] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Choose File..."},
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel"},
    };
    SDL_MessageBoxData mb{};
    mb.flags = SDL_MESSAGEBOX_WARNING;
    mb.title = "48K ROM not found";
    mb.message = msg.c_str();
    mb.numbuttons = 2;
    mb.buttons = buttons;
    int pressed = 0;
    if (!SDL_ShowMessageBox(&mb, &pressed) || pressed != 1) return false;
    Bytes data;
    if (!chooseRomFile(data)) return false;
    std::string err = paths::storeRom("48.rom", data);
    if (!err.empty()) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Not a 16K ROM image", err.c_str(), nullptr);
        if (data.size() != 16384) return false;
        log("%s", err.c_str());   // stored copy failed but the ROM itself is fine
    }
    rom = std::move(data);
    return true;
}

bool App::initWindow() {
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);

    const float par = prefs.aspectCorrection ? 1.0546f : 1.0f;
    const int w = int(std::lround(FrameMailbox::kWidth * prefs.windowScale * par));
    const int h = FrameMailbox::kHeight * prefs.windowScale + 24;
    window_ = SDL_CreateWindow("ZXSim", w, h, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!window_) {
        log("window creation failed: %s", SDL_GetError());
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "ZXSim", "Could not create an OpenGL 3.3 window.", nullptr);
        return false;
    }
    gl_ = SDL_GL_CreateContext(window_);
    if (!gl_) {
        log("GL context failed: %s", SDL_GetError());
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "ZXSim", "OpenGL 3.3 is not available on this system.", nullptr);
        return false;
    }
    SDL_GL_MakeCurrent(window_, gl_);
    SDL_GL_SetSwapInterval(1);
    if (!zxgl::load()) return false;
    density_ = SDL_GetWindowPixelDensity(window_);
    if (density_ <= 0) density_ = 1;
    uiScale_ = SDL_GetWindowDisplayScale(window_);
    if (uiScale_ <= 0) uiScale_ = 1;
    SDL_SetWindowMinimumSize(window_, 176, 148);
    return true;
}

bool App::initImGui() {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    imguiIni_ = paths::prefDir() + "imgui.ini";
    io.IniFilename = imguiIni_.c_str();
    ImGui::StyleColorsDark();

    // Rasterise the font at the real pixel size; FontGlobalScale maps it back to points.
    const float px = 15.0f * uiScale_;
    ImFont* font = nullptr;
    // Latin-1 plus the arrows used by the on-screen keyboard.
    static const ImWchar glyphRanges[] = {0x20, 0xFF, 0x2190, 0x2193, 0};
#ifdef _WIN32
    std::string root = getEnv("SystemRoot");
    if (root.empty()) root = "C:\\Windows";
    std::string ttf = root + "\\Fonts\\segoeui.ttf";
    if (paths::fileExists(ttf)) font = io.Fonts->AddFontFromFileTTF(ttf.c_str(), px, nullptr, glyphRanges);
#endif
    fontPx_ = px;
    if (!font) {
        ImFontConfig cfg;
        fontPx_ = std::floor(13.0f * uiScale_);
        cfg.SizePixels = fontPx_;
        io.Fonts->AddFontDefault(&cfg);
    }
    io.FontGlobalScale = 1.0f / density_;
    ImGui::GetStyle().ScaleAllSizes(uiScale_ / density_);

    if (!ImGui_ImplSDL3_InitForOpenGL(window_, gl_)) return false;
    if (!ImGui_ImplOpenGL3_Init("#version 330 core")) return false;
    imguiReady_ = true;
    return true;
}

int App::run(int argc, char** argv) {
    initLogging();
    startTime_ = nowSeconds();
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_GAMEPAD)) {
        log("SDL_Init failed: %s", SDL_GetError());
        return 1;
    }
    SDL_SetAppMetadata("ZXSim", "0.1", "dev.zxsim.ZXSim");
    log("SDL %d.%d.%d", SDL_MAJOR_VERSION, SDL_MINOR_VERSION, SDL_MICRO_VERSION);

    prefs = loadPrefs();
    recent = loadRecent();

    Bytes rom;
    if (!acquireRom(rom)) { SDL_Quit(); return 1; }

    if (!initWindow()) { shutdown(); return 1; }
    if (!initImGui()) { log("ImGui init failed"); shutdown(); return 1; }

    renderer_ = std::make_unique<Renderer>(mailbox_);
    if (!renderer_->init()) log("renderer init failed");
    display.load();
    if (std::string e = getEnv("ZXSIM_PRESET"); !e.empty()) display.test_preset(e);   // test hook, not saved
    if (std::string e = getEnv("ZXSIM_GLARE"); !e.empty()) display.glareOverride = e != "0";   // test hook, not saved
    display.pushToRenderer();

    if (getEnv("ZXSIM_NO_AUDIO").empty()) audio_.start();
    emulator_ = std::make_unique<Emulator>(rom, audio_.ring, mailbox_, audio_.sampleRate(), audio_.started());

    input_.send = [this](EmuCommand c) { emulator_->send(std::move(c)); };
    input_.onTurbo = [this](bool on) { turboHeld_ = on; updateTurbo(); };
    input_.setJoystick(prefs.joystick);
    input_.onMatrixChange = [this](KeyMask k) { heldMatrix = k; };
    gamepads_.open();

    emulator_->start();
    applyPrefs(nullptr);
    applied_ = prefs;
    appliedValid_ = true;
    if (auto trdos = paths::findRom("trdos.rom")) {
        emulator_->send(cmd::LoadTRDOSROM{std::move(*trdos), [this](bool ok) {
            post([this, ok] { trdosLoaded_ = ok; if (!ok) log("TR-DOS ROM rejected by machine"); });
        }});
    }
    applyWindowScale();
    restoreWindowState();
    SDL_ShowWindow(window_);
    SDL_RaiseWindow(window_);

    // Test hooks.
    snapshotPath_ = getEnv("ZXSIM_SNAPSHOT");
    snapshotAt_ = envDouble("ZXSIM_SNAPSHOT_AFTER", 2.0);
    snapshotUI_ = !getEnv("ZXSIM_SNAPSHOT_UI").empty();
    exitAt_ = envDouble("ZXSIM_EXIT_AFTER", 0);
    initHooks();

    for (int i = 1; i < argc; ++i)
        if (argv[i][0] != '-') openFile(argv[i]);
    stateInit();
    { bool anyFile = false; for (int i = 1; i < argc; ++i) anyFile = anyFile || argv[i][0] != '-'; if (!anyFile) offerResume(); }

    while (running_) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) handleEvent(e);
        if (!running_) break;

        std::vector<std::function<void()>> todo;
        { std::lock_guard<std::mutex> g(postLock_); todo.swap(posted_); }
        for (auto& f : todo) f();

        double now = nowSeconds();
        tick(now);

        if (SDL_GetWindowFlags(window_) & SDL_WINDOW_MINIMIZED) { SDL_Delay(30); continue; }

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        drawUI();
        ImGui::Render();

        int fbW = 0, fbH = 0;
        SDL_GetWindowSizeInPixels(window_, &fbW, &fbH);
        renderer_->aspectCorrection = prefs.aspectCorrection;
        renderer_->draw(fbW, fbH, menuBarPx_);
        maybeSnapshot(false);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        maybeSnapshot(true);
        SDL_GL_SwapWindow(window_);
    }
    shutdown();
    return 0;
}

void App::shutdown() {
    autoSaveOnQuit();
    if (window_ && emulator_) { saveWindowStateNow(); finishHooks(); }
    gamepads_.close();
    savePrefs(prefs);
    saveRecent(recent);
    if (emulator_) emulator_->stop();
    audio_.stop();
    display.flush(true);
    renderer_.reset();
    if (imguiReady_) {
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
        imguiReady_ = false;
    }
    if (gl_) SDL_GL_DestroyContext(gl_);
    gl_ = nullptr;
    if (window_) SDL_DestroyWindow(window_);
    window_ = nullptr;
    emulator_.reset();
    SDL_Quit();
}

// ---------------------------------------------------------------------------------------------
// Frame

void App::tick(double now) {
    if (now - lastStatus_ >= 0.05) {
        lastStatus_ = now;
        status = emulator_->status();
    }
    runHooks();
    if (!(SDL_GetWindowFlags(window_) & SDL_WINDOW_INPUT_FOCUS)) {
        input_.setGamepad(0);
    } else {
        input_.setGamepad(gamepads_.poll());
    }
    stateTick(now);
    if (exitAt_ > 0 && now - startTime_ >= exitAt_) running_ = false;
    if (debugEnabled() && now - lastDebug_ >= 1.0) {
        lastDebug_ = now;
        log("emu %.2f fps  disp %.1f Hz  audioPaced=%d level=%ldms underruns=%d  frames=%llu",
            status.fps, displayFPS(), status.audioPaced ? 1 : 0,
            long(1000.0 * double(status.audioLevel) / double(audio_.sampleRate())), status.underruns,
            (unsigned long long)status.frames);
    }
}

bool App::uiWantsKeyboard() const {
    if (!imguiReady_) return false;
    return statesFocused || ImGui::GetIO().WantTextInput ||
           ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
}

void App::drawUI() {
    const bool fs = fullscreen();
    const float barH = ImGui::GetFrameHeight();
    bool showBar = menuVisible && !fs;
    if (fs) {   // full screen: the menu bar slides in when the mouse touches the top edge or a menu is open
        const ImVec2 mp = ImGui::GetIO().MousePos;
        showBar = (mp.y >= 0 && mp.y < barH) ||
                  ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    }
    if (showBar) ui::drawMainMenuBar(*this);
    menuBarPx_ = (menuVisible && !fs) ? int(std::lround(barH * density_)) : 0;

    ui::drawStatusOverlay(*this, (menuVisible && !fs) ? barH : 0.0f);
    ui::drawKeyboardHelp(*this);
    ui::drawSettingsPanel(*this);
    ui::drawProfileManager(*this);
    ui::drawProfileDialogs(*this);
    display.flush(false);
    ui::drawTapeBlockWindow(*this);
    ui::drawSpectrumKeyboard(*this);
    ui::drawStatesWindow(*this);
    ui::drawToast(*this);
    ui::drawMessages(*this);
}

void App::maybeSnapshot(bool afterUI) {
    if (snapshotPath_.empty() || snapshotDone_ || snapshotUI_ != afterUI) return;
    if (nowSeconds() - startTime_ < snapshotAt_ || !renderer_->hasFrame()) return;
    snapshotDone_ = true;
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(window_, &w, &h);
    std::vector<uint8_t> rgba;
    if (renderer_->readPixels(w, h, rgba) && writePngRgba(snapshotPath_, w, h, rgba.data()))
        log("snapshot written to %s (%dx%d)", snapshotPath_.c_str(), w, h);
    else
        log("snapshot failed");
    running_ = false;
}

// ---------------------------------------------------------------------------------------------
// Events

void App::handleEvent(const SDL_Event& e) {
    ImGui_ImplSDL3_ProcessEvent(&e);
    switch (e.type) {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED: requestQuit(); break;
        case SDL_EVENT_WINDOW_FOCUS_LOST: input_.releaseAll(); break;
        case SDL_EVENT_GAMEPAD_ADDED:
        case SDL_EVENT_GAMEPAD_REMOVED: gamepads_.handleEvent(e); break;
        case SDL_EVENT_KEY_DOWN:
            if (ui::handleShortcut(*this, e.key)) break;
            if (uiWantsKeyboard()) break;
            input_.keyDown(e.key.scancode, e.key.repeat);
            break;
        case SDL_EVENT_KEY_UP: input_.keyUp(e.key.scancode); break;   // always: never leave a key stuck
        case SDL_EVENT_DROP_FILE:
            if (e.drop.data) openFile(e.drop.data);
            break;
        default: break;
    }
}

// ---------------------------------------------------------------------------------------------
// Actions

void App::post(std::function<void()> fn) {
    std::lock_guard<std::mutex> g(postLock_);
    posted_.push_back(std::move(fn));
}

void App::showMessage(const std::string& title, const std::string& text) {
    log("%s: %s", title.c_str(), text.c_str());
    messages.push_back({title, text, "", nullptr});
}

void App::confirm(const std::string& title, const std::string& text, const std::string& okLabel, std::function<void()> onOk,
                  const std::string& cancelLabel) {
    messages.push_back({title, text, okLabel, std::move(onOk), cancelLabel});
}

void App::openFile(const std::string& path) {
    const std::string ext = paths::extensionLower(path);
    const std::string name = paths::fileName(path);
    if (!supportedExtension(ext)) {
        showMessage("Unsupported file type", "ZXSim opens .tap .tzx .wav .trd .scl .sna .z80 .zxstate and .zip files.");
        return;
    }
    Bytes data;
    if (!paths::readFile(path, data)) { showMessage("Could not read file", path); return; }
    if (ext == "zxstate") {
        loadState(path);   // app/AppStates.cpp
        return;
    }
    emulator_->send(cmd::LoadFile{std::move(data), name, [this, name, path](std::string err) {
        post([this, name, path, err] {
            if (!err.empty()) { showMessage("Could not open " + name, err); return; }
            programOpened(name);
            addRecent(recent, path);
            noteOpened(path);
            saveRecent(recent);
        });
    }});
}

static void SDLCALL onOpenDialog(void* ud, const char* const* list, int /*filter*/) {
    auto* app = static_cast<App*>(ud);
    if (!list) return;   // error
    std::vector<std::string> files;
    for (int i = 0; list[i]; ++i) files.push_back(list[i]);
    app->post([app, files] { for (const auto& f : files) app->openFile(f); });
}

void App::openFileDialog() {
    static const SDL_DialogFileFilter filters[] = {
        {"Spectrum files", "tap;tzx;wav;trd;scl;sna;z80;zxstate;zip"},
        {"All files", "*"},
    };
    SDL_ShowOpenFileDialog(onOpenDialog, this, window_, filters, 2, nullptr, true);
}

void App::reset() { emulator_->send(cmd::Reset{}); }

void App::setPaused(bool p) {
    paused_ = p;
    emulator_->send(cmd::SetPaused{p});
}

void App::updateTurbo() { emulator_->send(cmd::SetTurbo{turboHeld_ || turboToggled_}); }

void App::toggleTurbo() {
    turboToggled_ = !turboToggled_;
    updateTurbo();
}

void App::tapePlayStop() {
    if (status.tapePlaying) emulator_->send(cmd::TapeStop{});
    else emulator_->send(cmd::TapePlay{});
}
void App::tapeRewind() { emulator_->send(cmd::TapeRewind{}); }
void App::ejectTape() { tapeFile.clear(); emulator_->send(cmd::EjectTape{}); }
void App::startAutoLoad() { emulator_->send(cmd::StartAutoLoad{}); }

bool App::fullscreen() const { return window_ && (SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN) != 0; }

void App::toggleFullscreen() {
    SDL_SetWindowFullscreen(window_, !fullscreen());
    input_.releaseAll();
}

void App::setWindowScale(int scale) {
    prefs.windowScale = std::clamp(scale, 1, 6);
    commitPrefs();
}

void App::applyWindowScale() {
    if (!window_ || fullscreen()) return;
    const float par = prefs.aspectCorrection ? 1.0546f : 1.0f;
    const float barPts = menuVisible ? fontPx_ / density_ + ImGui::GetStyle().FramePadding.y * 2 : 0.0f;
    float w = std::round(FrameMailbox::kWidth * prefs.windowScale * par) / density_;
    float h = float(FrameMailbox::kHeight * prefs.windowScale) / density_ + barPts;
    // Large scales (5x, 6x) may not fit: shrink to the screen, keeping the aspect.
    SDL_Rect usable;
    if (SDL_GetDisplayUsableBounds(SDL_GetDisplayForWindow(window_), &usable)) {
        int top = 0, left = 0, bottom = 0, right = 0;
        SDL_GetWindowBordersSize(window_, &top, &left, &bottom, &right);
        float k = std::min({1.0f, float(usable.w - left - right) / w, float(usable.h - top - bottom) / h});
        if (k < 1) { w = std::floor(w * k); h = std::floor(h * k); }
    }
    SDL_SetWindowSize(window_, int(w), int(h));
    if (debugEnabled()) log("window %dx%d pts (density %.2f, ui scale %.2f, bar %.1f pts)", int(w), int(h), density_, uiScale_, barPts);
}

void App::applyPrefs(const AppPrefs* old) {
    renderer_->frameBlending = prefs.frameBlending;
    renderer_->glare = prefs.glare;
    if (display.glareOverride >= 0) renderer_->glare = display.glareOverride != 0;
    renderer_->aspectCorrection = prefs.aspectCorrection;
    auto changed = [&](auto AppPrefs::*f) { return !old || old->*f != prefs.*f; };
    if (changed(&AppPrefs::fastLoad)) emulator_->send(cmd::SetFastLoad{prefs.fastLoad});
    if (changed(&AppPrefs::fastSave)) emulator_->send(cmd::SetFastSave{prefs.fastSave});
    if (changed(&AppPrefs::autoTape)) emulator_->send(cmd::SetAutoTape{prefs.autoTape});
    if (changed(&AppPrefs::autoLoadTape)) emulator_->send(cmd::SetAutoLoad{prefs.autoLoadTape});
    if (changed(&AppPrefs::tapeSound)) emulator_->send(cmd::SetTapeSound{prefs.tapeSound});
    if (changed(&AppPrefs::muted)) audio_.setMuted(prefs.muted);
    if (changed(&AppPrefs::joystick)) input_.setJoystick(prefs.joystick);
    if (old && (changed(&AppPrefs::windowScale) || changed(&AppPrefs::aspectCorrection))) applyWindowScale();
}

void App::commitPrefs() {
    prefs.windowScale = std::clamp(prefs.windowScale, 1, 6);
    AppPrefs old = applied_;
    applied_ = prefs;
    applyPrefs(appliedValid_ ? &old : nullptr);
    appliedValid_ = true;
    savePrefs(prefs);
}

void App::requestQuit() {
    const bool hooks = !snapshotPath_.empty() || exitAt_ > 0;
    if (!hooks) {
        for (int d = 0; d < 4; ++d) {
            if (!status.dirty[d]) continue;
            confirm(std::string("Disk ") + char('A' + d) + " has unsaved changes",
                    "Quit and lose the changes? (Use File > Save Disk As to keep them.)", "Quit Anyway",
                    [this] { running_ = false; });
            return;
        }
        if (status.recordedUnsaved > 0) {
            confirm(std::to_string(status.recordedUnsaved) + " recorded tape block(s) have not been saved",
                    "Quit and lose them?", "Quit Anyway", [this] { running_ = false; });
            return;
        }
    }
    running_ = false;
}

}  // namespace zx
