#include "ConsolePanels.hpp"
#include "ConsoleWidgets.hpp"

namespace vrr::ui::detail {
using namespace app;

void PracticePanel(const WorkbenchView& view, CommandSink& cmd) {
    Section("追头练习与基准");
    Notice("先熟悉 3 秒。自由练习按 Esc 结束，再选“查看结果”。基准固定 20 秒，不显示成绩，不安排作答。");
    if (view.session.paused) {
        Notice("失焦已暂停，输入积压已清空。");
        if (ImGui::Button("继续练习")) cmd.emplace_back(ResumeSession{});
        if (ImGui::Button("结束练习")) cmd.emplace_back(CancelSession{});
    } else {
        if (ImGui::Button("开始练习")) cmd.emplace_back(StartSession{Activity::Practice});
        if (ImGui::Button("开始基准")) cmd.emplace_back(StartSession{Activity::Benchmark});
    }
}

void PracticeHud(const WorkbenchView& view, ImVec2 display) {
    const auto& p = view.practice;
    const bool benchmark = view.session.activity == Activity::Benchmark;
    if (benchmark && !p.warmup && p.remaining <= 0) return;
    ImGui::SetNextWindowPos({display.x - 12, display.y - 12}, ImGuiCond_Always, {1, 1});
    ImGui::SetNextWindowBgAlpha(.9f);
    if (ImGui::Begin("##practiceHud", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDecoration |
        ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing)) {
        if (p.warmup) ImGui::Text("熟悉 · %.1f s", p.remaining);
        else if (benchmark) ImGui::Text("剩余 %.1f s", p.remaining);
        else {
            ImGui::TextUnformatted("自由练习 · Esc 结束");
            if (p.sampled) {
                ImGui::Text("On-Head %.0f%% · 峰值 %.1f deg", p.onHeadPct, p.peakError);
                ImGui::Text("%s %.1f deg", p.signedYawError < 0 ? "向左" : "向右", p.error);
                ImGui::ProgressBar(static_cast<float>(std::clamp(.5 + p.signedYawError / 60, 0.0, 1.0)), {170, 0}, "");
            } else Notice("角误差 / On-Head：无数据");
            Notice("RT / 恢复：无数据");
        }
    }
    ImGui::End();
}
} // namespace vrr::ui::detail
