#include <imgui.h>
#include <imgui_internal.h>

#include "settings/Skin.h"
#include "ui/Ui.h"

namespace zx::ui {

std::string skinTitle(const Skin& s) {
    ImFont* font = ImGui::GetFont();
    bool complete = true;
    for (const char *p = s.title.c_str(), *end = p + s.title.size(); p < end && complete;) {
        unsigned int c = 0;
        const int n = ImTextCharFromUtf8(&c, p, end);
        if (n <= 0) break;
        complete = font->FindGlyphNoFallback(ImWchar(c)) != nullptr;
        p += n;
    }
    if (complete) return s.title;
    std::string t = s.id;
    for (char& c : t) if (c == '-') c = ' ';
    if (!t.empty() && t[0] >= 'a' && t[0] <= 'z') t[0] = char(t[0] - 32);
    return t;
}

}  // namespace zx::ui
