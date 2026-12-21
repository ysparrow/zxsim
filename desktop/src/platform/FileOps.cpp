#include "platform/FileOps.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <filesystem>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#pragma comment(lib, "shell32.lib")
#else
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#endif

namespace zx::paths {

#ifdef _WIN32
static std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), w.data(), n);
    return w;
}

static std::wstring nativeFull(const std::string& path) {
    std::wstring w = widen(path);
    std::replace(w.begin(), w.end(), L'/', L'\\');
    wchar_t buf[MAX_PATH * 4];
    DWORD n = GetFullPathNameW(w.c_str(), DWORD(sizeof buf / sizeof buf[0]), buf, nullptr);
    return n > 0 && n < sizeof buf / sizeof buf[0] ? std::wstring(buf, n) : w;
}

std::string moveToTrash(const std::string& path) {
    std::wstring from = nativeFull(path);
    from.push_back(L'\0');   // double-NUL terminated list
    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
    int r = SHFileOperationW(&op);
    if (r != 0 || op.fAnyOperationsAborted) return "The file could not be moved to the Recycle Bin (error " + std::to_string(r) + ").";
    return {};
}

void showInFileManager(const std::string& path) {
    std::wstring args = L"/select,\"" + nativeFull(path) + L"\"";
    ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
}
#else
namespace fs = std::filesystem;

std::string moveToTrash(const std::string& path) {
    const char* xdg = std::getenv("XDG_DATA_HOME");
    const char* home = std::getenv("HOME");
    fs::path base = (xdg && *xdg) ? fs::path(xdg) : fs::path(home ? home : ".") / ".local" / "share";
    fs::path files = base / "Trash" / "files", info = base / "Trash" / "info";
    std::error_code ec;
    fs::create_directories(files, ec);
    fs::create_directories(info, ec);
    fs::path src(path);
    std::string name = src.filename().string();
    fs::path dst = files / name;
    for (int i = 2; fs::exists(dst, ec) && i < 1000; ++i) dst = files / (src.stem().string() + "." + std::to_string(i) + src.extension().string());
    // .trashinfo with a percent-encoded absolute path.
    std::string abs = fs::absolute(src, ec).string(), enc;
    for (unsigned char c : abs) {
        if (std::isalnum(c) || c == '/' || c == '-' || c == '_' || c == '.' || c == '~') enc += char(c);
        else { char b[4]; std::snprintf(b, sizeof b, "%%%02X", c); enc += b; }
    }
    char date[32];
    std::time_t t = std::time(nullptr);
    std::tm tmv{};
    localtime_r(&t, &tmv);
    std::strftime(date, sizeof date, "%Y-%m-%dT%H:%M:%S", &tmv);
    fs::path infoFile = info / (dst.filename().string() + ".trashinfo");
    if (FILE* f = std::fopen(infoFile.string().c_str(), "w")) {
        std::fprintf(f, "[Trash Info]\nPath=%s\nDeletionDate=%s\n", enc.c_str(), date);
        std::fclose(f);
    }
    fs::rename(src, dst, ec);
    if (ec) {   // other file system: copy + remove
        fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
        if (!ec) fs::remove(src, ec);
    }
    if (ec) { fs::remove(infoFile, ec); return "Could not move the file to the trash: " + ec.message(); }
    return {};
}

void showInFileManager(const std::string& path) {
    std::string dir = fs::path(path).parent_path().string();
    std::string url = "file://" + dir;
    SDL_OpenURL(url.c_str());
}
#endif

}  // namespace zx::paths
