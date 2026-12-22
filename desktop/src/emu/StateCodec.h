// Port of Sources/ZXSim/Emu/StateSupport.swift: the app side of the machine's save-state API
// (StateCodec) and the States folder (StateStore). No SDL / GUI dependencies so it is unit-testable.
// The functions taking a ZXMachine* must be called on the emulation thread only.
#pragma once
#include <cstdint>
#include <ctime>
#include <optional>
#include <string>
#include <vector>

#include "emu/MachineKind.h"

struct ZXMachine;

namespace zx {

using Bytes = std::vector<uint8_t>;

// What the app needs to know about a saved state without loading it.
struct StateSummary {
    std::string title;
    int64_t created = 0;       // Unix seconds, 0 = unknown
    uint64_t frames = 0;
    bool hasTape = false;
    std::vector<int> drives;   // 0..3
    bool inTRDOS = false;
    Bytes thumbnail;           // PNG, may be empty
    MachineKind machine = MachineKind::Spectrum;
    uint32_t romCRC = 0;       // NES only: the ROM the state belongs to
    std::string romName;
};

// The extension of a file name, lower case, without the dot ("" if none).
std::string fileExtension(const std::string& name);
// The file types the app opens.
bool isSupportedExtension(const std::string& ext);

namespace state {

constexpr const char* kExtension = "zxstate";
constexpr const char* kNesExtension = "nesstate";
constexpr const char* extensionFor(MachineKind m) { return m == MachineKind::Nes ? kNesExtension : kExtension; }
// The machine of a state file by its name; nothing if it is not a state.
std::optional<MachineKind> machineOfFile(const std::string& path);

// PNG of w x h RGB triples.
Bytes pngRgb(const uint8_t* rgb, int w, int h);

// PNG of a framebuffer (ZX_SCREEN_W x ZX_SCREEN_H palette indices) in the plain palette.
Bytes png(const uint8_t* framebuffer);
// Serialises the machine; the thumbnail is the current framebuffer. Empty on failure.
Bytes save(ZXMachine* m, const std::string& title, int64_t created);
// Restores a state. `warning` is set on success when the file came from other ROMs.
bool load(ZXMachine* m, const Bytes& data, std::string& error, std::string& warning);
// Standard .z80 v3 snapshot of the current machine. Empty on failure.
Bytes z80(ZXMachine* m);
// Reads the description of a state file (does not touch a machine).
std::optional<StateSummary> summary(const Bytes& data);
// The same for a .nesstate; `error` says why it cannot be read.
std::optional<StateSummary> nesSummary(const Bytes& data, std::string* error = nullptr);

}  // namespace state

struct StateEntry {
    enum class Kind { Quick, Auto, Saved };
    std::string path;
    StateSummary summary;
    int64_t date = 0;     // when it was saved (file header, else file date)
    Kind kind = Kind::Saved;

    const char* kindName() const;
    std::string contents() const;   // "tape, disk A+B, in TR-DOS"
};

// The folder of saved states: <pref dir>/States (override: ZXSIM_STATES_DIR).
class StateStore {
public:
    explicit StateStore(std::string directory);
    static StateStore standard(const std::string& prefDir);   // <prefDir>/States unless ZXSIM_STATES_DIR is set

    static constexpr const char* kQuickSuffix = ".quick";
    static constexpr const char* kAutosaveName = "Auto-save on quit";

    // A file-system safe version of a program name.
    static std::string sanitize(const std::string& name);
    // "Exolon.tap.zip" -> "Exolon" (strips known file extensions repeatedly).
    static std::string programName(const std::string& fileName);

    const std::string& directory() const { return dir_; }   // native separators, no trailing separator
    std::string quickPath(const std::string& program, MachineKind machine = MachineKind::Spectrum) const;
    std::string autosavePath(MachineKind machine = MachineKind::Spectrum) const;
    // "Exolon 2026-12-21 19.40.05.zxstate" (local time)
    std::string suggestedName(const std::string& program, int64_t when, MachineKind machine = MachineKind::Spectrum) const;
    // The newer of the two auto-saves: the one to offer at launch.
    std::optional<StateEntry> newestAutosave() const;
    static StateEntry::Kind kind(const std::string& path);

    std::optional<StateEntry> entry(const std::string& path) const;
    std::vector<StateEntry> entries() const;   // readable states, newest first
    bool hasQuickState(MachineKind machine = MachineKind::Spectrum) const;                // file names only
    // This program's quick slot, else the newest quick save of any program.
    std::optional<StateEntry> quickLoadTarget(const std::string& program, MachineKind machine = MachineKind::Spectrum) const;
    // Atomic write (temp file + rename), creating the folder. Returns an error message or empty.
    static std::string write(const Bytes& data, const std::string& path);
    std::string ensureDirectory() const;

private:
    std::string dir_;
};

}  // namespace zx
