// Battery saves, the ROM index and the routing of files to a machine (port of Emu/NESSaves.swift).
// No SDL / GUI dependencies.
#pragma once
#include <cstdint>
#include <optional>
#include <string>

#include "emu/NesSupport.h"

namespace zx {

// The folder of battery saves: <pref dir>/NES Saves (override: ZXSIM_NES_SAVES_DIR). The ROM index
// lives there too.
class BatteryStore {
public:
    explicit BatteryStore(std::string directory);
    static BatteryStore standard(const std::string& prefDir);

    const std::string& directory() const { return dir_; }
    // "<sanitised game name>-<crc32>.sav"
    std::string path(const std::string& game, uint32_t crc32) const;

    struct Loaded {
        enum Kind {
            None,
            Data,
            WrongSize,   // the file did not fit the cartridge; it was renamed to `movedTo`
            Unusable,    // the file cannot be read or moved aside: it must not be overwritten
        } kind = None;
        Bytes data;
        size_t actualSize = 0;
        std::string movedTo, reason;
    };
    Loaded load(const std::string& path, size_t expectedSize) const;
    // Keeps a copy of the file as "x.sav.bak" (before a save state replaces battery RAM).
    // Returns an error message or empty.
    static std::string backUp(const std::string& path);
    // Atomic, creates the folder. Returns an error message or empty.
    static std::string write(const Bytes& data, const std::string& path);

private:
    std::string dir_;
};

// What is remembered per game, keyed by the CRC32 of its ROM: where it was last opened from (a state
// only names its ROM) and the region chosen for it.
class NesLibrary {
public:
    explicit NesLibrary(std::string file) : file_(std::move(file)) {}
    static NesLibrary standard(const std::string& prefDir);

    NesRegionChoice region(uint32_t crc) const;
    void setRegion(uint32_t crc, NesRegionChoice r);
    void record(uint32_t crc, const std::string& path);
    std::string path(uint32_t crc) const;   // "" if unknown or gone

    struct Found { NesCartridge cartridge; std::string path; };
    // The indexed ROM, verified to have this CRC, with its remembered region.
    std::optional<Found> cartridge(uint32_t crc) const;

private:
    std::string file_;
};

// Which machine a file belongs to.
struct FileRoute {
    enum Kind {
        NesRom,          // a .nes image, or the one inside a zip
        NesState,
        SpectrumState,
        Spectrum,        // everything else goes to the Spectrum, which reports what it cannot use
        Unsupported,
        Unreadable,
    } kind = Unsupported;
    NesCartridge cartridge;   // NesRom only

    bool isNes() const { return kind == NesRom || kind == NesState; }
};
FileRoute routeFile(const std::string& path);

// The best entry of a zip with one of these extensions (lower case, best first).
struct ZipEntry { Bytes data; std::string name; };
std::optional<ZipEntry> zipEntry(const Bytes& zip, const std::vector<const char*>& extensions);

}  // namespace zx
