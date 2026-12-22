// A short message that fades out over the game screen ("State saved"); App::toast() sets it.
#include <imgui.h>

#include <algorithm>

#include "app/App.h"
#include "platform/Log.h"
#include "ui/Ui.h"

namespace zx::ui {

void drawToast(App& app) {
    const double age = nowSeconds() - app.toastTime;
    const double hold = 1.6, fade = 0.5;
    if (app.toastText.empty() || age < 0 || age > hold + fade) return;
    const float alpha = age <= hold ? 1.0f : float(1.0 - (age - hold) / fade);
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const ImVec2 ts = ImGui::CalcTextSize(app.toastText.c_str());
    const float pad = ImGui::GetFontSize() * 0.7f;
    const ImVec2 vp = ImGui::GetMainViewport()->Size;
    const ImVec2 size(ts.x + pad * 2, ts.y + pad);
    const ImVec2 p0((vp.x - size.x) * 0.5f, vp.y - size.y - ImGui::GetFontSize() * 1.6f);
    dl->AddRectFilled(p0, ImVec2(p0.x + size.x, p0.y + size.y), IM_COL32(0, 0, 0, int(180 * alpha)), 6.0f);
    dl->AddText(ImVec2(p0.x + pad, p0.y + pad * 0.5f), IM_COL32(255, 255, 255, int(255 * alpha)), app.toastText.c_str());
}

}  // namespace zx::ui
