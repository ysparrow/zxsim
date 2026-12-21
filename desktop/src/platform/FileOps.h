// OS integration for the States window: Recycle Bin / XDG trash and "show in file manager".
#pragma once
#include <string>

namespace zx::paths {

// Moves a file to the Recycle Bin (Windows) or the XDG trash (Linux). Returns an error message or empty.
std::string moveToTrash(const std::string& path);
// Windows: Explorer with the file selected. Elsewhere: opens the containing folder.
void showInFileManager(const std::string& path);

}  // namespace zx::paths
