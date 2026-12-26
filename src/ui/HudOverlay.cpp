#include "ConsolePanels.hpp"
#include "ConsoleWidgets.hpp"

namespace vrr::ui::detail {

void BlindHudOverlay(const BlindTabState& s, ImVec2 display, float scale) {
    const auto& hud = s.hud;
    if (!hud.isCountdown && !hud.isHeadTrack) return;
    constexpr const char* segments[] = {"A", "B", "X"};
    const char* segment = hud.segmentIndex >= 0 && hud.segmentIndex < IM_ARRAYSIZE(segments)
        ? segments[hud.segmentIndex] : "?";
    constexpr auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
        ImGuiWindowFlags_AlwaysAutoResize;
    const ImVec2 padding{12.0f * scale, 6.0f * scale};
    const float maxTextWidth = std::max(1.0f, display.x - 2.0f * (padding.x + 6.0f * scale));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, padding);
    ImGui::SetNextWindowPos({display.x * 0.5f, display.y * (hud.isCountdown ? 0.16f : 0.05f)},
                            ImGuiCond_Always, {0.5f, 0.0f});
    ImGui::SetNextWindowBgAlpha(0.90f);
    if (ImGui::Begin(hud.isCountdown ? "##blindCountdownHud" : "##blindTrackingHud", nullptr, flags)) {
        const float left = ImGui::GetCursorPosX();
        ImGui::PushTextWrapPos(left + maxTextWidth);
        if (hud.isCountdown) {
            char round[96];
            std::snprintf(round, sizeof(round), "第 %d / %d 轮 · 准备片段 %s", s.completedRounds + 1,
                          s.totalRounds, segment);
            constexpr const char* tip = "移动靶已固定在最左侧";
            const float width = std::min(maxTextWidth, std::max(ImGui::CalcTextSize(round).x, ImGui::CalcTextSize(tip).x));
            const auto centered = [&](const char* text, const ImVec4& color) {
                ImGui::SetCursorPosX(left + std::max(0.0f, (width - ImGui::CalcTextSize(text).x) * 0.5f));
                ImGui::TextColored(color, "%s", text);
            };
            centered(round, kSubtle);
            char digit[16];
            std::snprintf(digit, sizeof(digit), "%d", std::max(1, static_cast<int>(std::ceil(hud.remainingSec))));
            ImGui::SetWindowFontScale(2.4f);
            centered(digit, kAccent);
            ImGui::SetWindowFontScale(1.0f);
            centered(tip, kSubtle);
        } else {
            constexpr ImVec4 gold{1.0f, 0.84f, 0.12f, 1.0f};
            ImGui::TextColored(hud.onHead ? gold : kAccent, "片段 %s · 得分 %.0f · 锁头 %.0f%% · 剩余 %.1f s",
                               segment, hud.trackScore, hud.trackOnHeadPct, hud.remainingSec);
        }
        ImGui::PopTextWrapPos();
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

} // namespace vrr::ui::detail
