#include "ConsolePanels.hpp"
#include "ConsoleWidgets.hpp"

namespace vrr::ui::detail {

void BlindHudOverlay(const app::SubjectView& s, ImVec2 display, float scale) {
    const auto index = s.segment;
    const bool countdown = s.phase == app::PublicPhase::Countdown;
    const bool rest = s.phase == app::PublicPhase::Rest;
    if (!countdown && !rest && !s.crosshair) return;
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
    if (ImGui::Begin(countdown || rest ? "##blindCountdownHud" : "##blindTrackingHud", nullptr, flags)) {
        const float left = ImGui::GetCursorPosX();
        ImGui::PushTextWrapPos(left + maxTextWidth);
        if (rest) {
            ImGui::TextColored(kAccent, "休息 · 请保持窗口在前台");
            Notice("固定时长，到时自动继续；Esc 结束。");
        } else if (countdown) {
            char round[96];
            std::snprintf(round, sizeof(round), "题目 %d · 准备片段 %s", s.ordinal, segment);
            constexpr const char* tip = "准备就绪后开始";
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
            ImGui::TextColored(kAccent, "题目 %d · 片段 %s", s.ordinal, segment);
        }
        ImGui::PopTextWrapPos();
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

void PracticeHud(const WorkbenchView& view, ImVec2 display) {
    const auto& p = view.practice;
    const bool benchmark = view.session.activity == app::Activity::Benchmark;
    ImGui::SetNextWindowPos({display.x - 12, display.y - 12}, ImGuiCond_Always, {1,1});
    ImGui::SetNextWindowBgAlpha(.9f);
    if (ImGui::Begin("##practiceHud",nullptr,ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDecoration |
        ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing)) {
        const bool cover = p.mode == app::PracticeMode::PeekAcquisition || p.mode == app::PracticeMode::PeekSimple;
        if (p.warmup) ImGui::Text("熟悉 · %.1f s",p.remaining);
        else if (benchmark) {
            // A CoverPeek countdown would reveal the random onset or the catch interval.
            if (cover) ImGui::TextUnformatted("基准进行中");
            else ImGui::Text("剩余 %.1f s",p.remaining);
        } else {
            if (cover) ImGui::Text("CoverPeek · %.0f m",p.depth);
            else ImGui::Text("ADAD · %.0f m · %.1f s",p.depth,p.remaining);
            Notice(p.hitFeedback ? "命中反馈开启 · Esc 结束" : "命中反馈关闭 · Esc 结束");
            if (p.sampled) {
                ImGui::Text("%s %.1f deg · 峰值 %.1f deg",p.signedYawError < 0 ? "向左" : "向右",p.error,p.peakError);
                ImGui::ProgressBar(static_cast<float>(std::clamp(.5 + p.signedYawError/60,0.,1.)),{170,0},"");
            } else Notice("角误差：—");
            if (p.lastOnHeadPct) ImGui::Text("上次 On-Head %.1f%%",*p.lastOnHeadPct); else Notice("上次 On-Head：—");
            if (p.lastRtMs) ImGui::Text("上次 RT (sample) %.1f ms",*p.lastRtMs); else Notice("上次 RT (sample)：—");
            if (p.lastRecoveryMs) ImGui::Text("上次恢复 %.1f ms",*p.lastRecoveryMs); else Notice("上次恢复：—");
        }
    }
    ImGui::End();
}

} // namespace vrr::ui::detail
