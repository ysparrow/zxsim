// On-screen Spectrum 48K keyboard (port of UI/KeyboardOverlay.swift). Click a key to press it;
// CAPS SHIFT / SYMBOL SHIFT latch until the next key is released. Keys reach the machine through
// InputManager::setVirtualKeys, so they merge with the physical keyboard.
#include <imgui.h>

#include <algorithm>
#include <vector>

#include "app/App.h"
#include "ui/Ui.h"

namespace zx::ui {

namespace {

struct Cap {
    const char* label;
    const char* keyword;
    const char* sym;
    MatrixKey key;
    float width;
};

// Arrow keywords on keys 5-8 need glyphs the loaded font may lack: fall back to ASCII.
struct Arrows { const char *l, *d, *u, *r; };

std::vector<std::vector<Cap>> buildRows(const Arrows& a) {
    using namespace key;
    return {
        {{"1", "EDIT", "!", k1, 1}, {"2", "CAPS LOCK", "@", k2, 1}, {"3", "TRUE VID", "#", k3, 1},
         {"4", "INV VID", "$", k4, 1}, {"5", a.l, "%", k5, 1}, {"6", a.d, "&", k6, 1}, {"7", a.u, "'", k7, 1},
         {"8", a.r, "(", k8, 1}, {"9", "GRAPHICS", ")", k9, 1}, {"0", "DELETE", "_", k0, 1}},
        {{"Q", "PLOT", "<=", q, 1}, {"W", "DRAW", "<>", w, 1}, {"E", "REM", ">=", e, 1}, {"R", "RUN", "<", r, 1},
         {"T", "RAND", ">", t, 1}, {"Y", "RETURN", "[", y, 1}, {"U", "IF", "]", u, 1}, {"I", "INPUT", "\xC2\xA9", i, 1},
         {"O", "POKE", ";", o, 1}, {"P", "PRINT", "\"", p, 1}},
        {{"A", "NEW", "~", key::a, 1}, {"S", "SAVE", "|", s, 1}, {"D", "DIM", "\\", d, 1}, {"F", "FOR", "{", f, 1},
         {"G", "GOTO", "}", g, 1}, {"H", "GOSUB", "^", h, 1}, {"J", "LOAD", "-", j, 1}, {"K", "LIST", "+", k, 1},
         {"L", "LET", "=", l, 1}, {"ENTER", "", "", enter, 1.4f}},
        {{"CAPS SHIFT", "", "", caps, 1.5f}, {"Z", "COPY", ":", z, 1}, {"X", "CLEAR", "\xC2\xA3", x, 1},
         {"C", "CONT", "?", c, 1}, {"V", "CLS", "/", v, 1}, {"B", "BORDER", "*", b, 1}, {"N", "NEXT", ",", n, 1},
         {"M", "PAUSE", ".", m, 1}, {"SYMBOL SHIFT", "", "", sym, 1.5f}, {"SPACE", "BREAK", "", space, 1.6f}},
    };
}

float textWidth(ImFont* font, float size, const char* t) { return font->CalcTextSizeA(size, 1e9f, 0, t).x; }

void centered(ImDrawList* dl, ImFont* font, float size, ImVec2 center, ImU32 col, const char* t) {
    ImVec2 sz = font->CalcTextSizeA(size, 1e9f, 0, t);
    dl->AddText(font, size, ImVec2(center.x - sz.x * 0.5f, center.y - sz.y * 0.5f), col, t);
}

}  // namespace

void drawSpectrumKeyboard(App& app) {
    static KeyMask latched = 0, published = 0;
    static int pressed = -1;          // flat index of the key under the mouse
    static double pressStart = 0;
    InputManager& in = app.input();

    if (!app.showSpectrumKeyboard) {
        if (published != 0 || latched != 0 || pressed >= 0) {
            latched = 0; pressed = -1; published = 0;
            in.setVirtualKeys(0);
        }
        return;
    }

    ImFont* font = ImGui::GetFont();
    const bool arrowGlyphs = font->FindGlyphNoFallback(0x2190) != nullptr;
    static const Arrows uni{"\xE2\x86\x90", "\xE2\x86\x93", "\xE2\x86\x91", "\xE2\x86\x92"};
    static const Arrows ascii{"<-", "DOWN", "UP", "->"};
    static const std::vector<std::vector<Cap>> rowsUni = buildRows(uni), rowsAscii = buildRows(ascii);
    const auto& rows = arrowGlyphs ? rowsUni : rowsAscii;

    const float fs = ImGui::GetFontSize();
    // Default: as wide as the Mac panel (760 pt at 15 pt text) but never wider than the window, bottom centre.
    const ImVec2 vp = ImGui::GetMainViewport()->Size;
    const float w = std::min(fs * 50.7f, vp.x - fs * 2);
    const float h = w * (290.0f / 760.0f) + ImGui::GetFrameHeight();
    ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2((vp.x - w) * 0.5f, vp.y - h - fs), ImGuiCond_FirstUseEver);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.13f, 0.13f, 0.13f, 1));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    const bool open = ImGui::Begin("Spectrum Keyboard", &app.showSpectrumKeyboard,
                                   ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                                       ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (!open) { ImGui::End(); return; }

    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float margin = std::max(6.0f, fs * 0.8f), gap = std::max(3.0f, fs * 0.4f);
    float maxUnits = 0;
    for (const auto& row : rows) {
        float u = 0;
        for (const Cap& k : row) u += k.width;
        maxUnits = std::max(maxUnits, u);
    }
    const float unit = (avail.x - 2 * margin - gap * 10) / maxUnits;
    const float rowH = (avail.y - 2 * margin - gap * 3) / 4;

    int activeKey = -1;
    KeyMask pressedMask = 0;
    int idx = 0;
    const double now = ImGui::GetTime();
    struct Drawn { ImVec2 a, b; const Cap* cap; int index; };
    std::vector<Drawn> drawn;
    for (size_t r = 0; r < rows.size(); ++r) {
        const float indent = r == 1 ? unit * 0.25f : r == 2 ? unit * 0.5f : 0;
        float x = origin.x + margin + indent;
        const float y = origin.y + margin + float(r) * (rowH + gap);
        for (const Cap& k : rows[r]) {
            const float w = unit * k.width;
            ImGui::SetCursorScreenPos(ImVec2(x, y));
            ImGui::PushID(idx);
            ImGui::InvisibleButton("k", ImVec2(std::max(w, 1.0f), std::max(rowH, 1.0f)));
            ImGui::PopID();
            const bool shift = k.key.mask() == key::caps.mask() || k.key.mask() == key::sym.mask();
            if (ImGui::IsItemClicked(0)) {
                if (shift) latched ^= k.key.mask();
                else { pressed = idx; pressStart = now; }
            }
            if (!shift && ImGui::IsItemActive()) activeKey = idx;
            drawn.push_back({ImVec2(x, y), ImVec2(x + w, y + rowH), &k, idx});
            x += w + gap;
            ++idx;
        }
    }
    // Release: the key must be held for at least 80 ms so a quick click is still seen by the ROM.
    if (pressed >= 0 && activeKey != pressed && now - pressStart >= 0.08) {
        pressed = -1;
        latched = 0;
    }
    for (const Drawn& d : drawn)
        if (d.index == pressed) pressedMask = d.cap->key.mask();

    const KeyMask want = latched | pressedMask;
    if (want != published) { published = want; in.setVirtualKeys(want); }

    const ImU32 cBlue = IM_COL32(26, 77, 179, 255), cRed = IM_COL32(204, 26, 26, 255), cBlack = IM_COL32(0, 0, 0, 255);
    for (const Drawn& d : drawn) {
        const KeyMask m = d.cap->key.mask();
        const bool on = (app.heldMatrix & m) || (latched & m) || d.index == pressed;
        const float rounding = std::min(7.0f, rowH * 0.12f);
        dl->AddRectFilled(d.a, d.b, on ? IM_COL32(255, 149, 0, 255) : IM_COL32(224, 224, 224, 255), rounding);
        dl->AddRect(d.a, d.b, IM_COL32(77, 77, 77, 255), rounding);
        const bool longLabel = strlen(d.cap->label) > 2;
        const float labelSize = std::max(7.0f, rowH * (longLabel ? 0.19f : 0.34f));
        const ImVec2 mid((d.a.x + d.b.x) * 0.5f, (d.a.y + d.b.y) * 0.5f + (longLabel ? 0 : rowH * 0.04f));
        centered(dl, font, labelSize, mid, cBlack, d.cap->label);
        if (*d.cap->keyword) {
            float ks = std::max(6.0f, rowH * 0.14f);
            const float w = d.b.x - d.a.x - 4;
            while (ks > 6.0f && textWidth(font, ks, d.cap->keyword) > w) ks -= 0.5f;
            centered(dl, font, ks, ImVec2(mid.x, d.a.y + ks * 0.5f + rowH * 0.06f), cBlue, d.cap->keyword);
        }
        if (*d.cap->sym) {
            const float ss = std::max(7.0f, rowH * 0.20f);
            const ImVec2 sz = font->CalcTextSizeA(ss, 1e9f, 0, d.cap->sym);
            dl->AddText(font, ss, ImVec2(d.b.x - sz.x - rowH * 0.1f, d.b.y - sz.y - rowH * 0.06f), cRed, d.cap->sym);
        }
    }
    ImGui::End();
}

}  // namespace zx::ui
