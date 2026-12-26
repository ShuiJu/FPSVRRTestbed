#include "ConsolePanels.hpp"
#include "ConsoleWidgets.hpp"

namespace vrr::ui::detail {

void BlindHudOverlay(const app::SubjectView& s, int index, ImVec2 display, float scale) {
    const bool countdown = s.phase == app::PublicPhase::Countdown;
    if (!countdown && !s.crosshair) return;
    constexpr const char* segments[] = {"A", "B", "X"};
    const char* segment = index >= 0 && index < IM_ARRAYSIZE(segments) ? segments[index] : "?";
    constexpr auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
        ImGuiWindowFlags_AlwaysAutoResize;
    const ImVec2 padding{12.0f * scale, 6.0f * scale};
    const float maxTextWidth = std::max(1.0f, display.x - 2.0f * (padding.x + 6.0f * scale));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, padding);
    ImGui::SetNextWindowPos({display.x * 0.5f, display.y * (countdown ? 0.16f : 0.05f)},
                            ImGuiCond_Always, {0.5f, 0.0f});
    ImGui::SetNextWindowBgAlpha(0.90f);
    if (ImGui::Begin(countdown ? "##blindCountdownHud" : "##blindTrackingHud", nullptr, flags)) {
        const float left = ImGui::GetCursorPosX();
        ImGui::PushTextWrapPos(left + maxTextWidth);
        if (countdown) {
            char round[96];
            std::snprintf(round, sizeof(round), "第 %d 轮 · 准备片段 %s", s.ordinal, segment);
            constexpr const char* tip = "移动靶已固定在最左侧";
            const float width = std::min(maxTextWidth, std::max(ImGui::CalcTextSize(round).x, ImGui::CalcTextSize(tip).x));
            const auto centered = [&](const char* text, const ImVec4& color) {
                ImGui::SetCursorPosX(left + std::max(0.0f, (width - ImGui::CalcTextSize(text).x) * 0.5f));
                ImGui::TextColored(color, "%s", text);
            };
            centered(round, kSubtle);
            char digit[16];
            std::snprintf(digit, sizeof(digit), "%d", std::max(1, static_cast<int>(std::ceil(s.remaining))));
            ImGui::SetWindowFontScale(2.4f);
            centered(digit, kAccent);
            ImGui::SetWindowFontScale(1.0f);
            centered(tip, kSubtle);
        } else {
            ImGui::TextColored(kAccent, "片段 %s · 剩余 %.1f s", segment, s.remaining);
        }
        ImGui::PopTextWrapPos();
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

} // namespace vrr::ui::detail
