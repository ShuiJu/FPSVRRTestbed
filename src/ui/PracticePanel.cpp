#include "ConsolePanels.hpp"
#include "ConsoleWidgets.hpp"

namespace vrr::ui::detail {
using namespace app;

void PracticePanel(const WorkbenchView& view, CommandSink& cmd) {
    Section("独立 Aim Trainer");
    Notice("每段先熟悉 3 秒。掩体为参数化 CS2 风格近似，非实测标定；仅报告采样/提交 RT，不是视觉 RT。");
    if (view.session.paused) {
        Notice("失焦已暂停，本段已作废，继续时重新抽取。");
        if (ImGui::Button("继续练习")) cmd.emplace_back(ResumeSession{});
        if (ImGui::Button("结束练习")) cmd.emplace_back(CancelSession{});
        return;
    }
    if (!view.input.packetQpc) Notice("真人任务需要前台逐包输入。");
    auto& store = *ImGui::GetStateStorage();
    const auto feedbackId = ImGui::GetID("practice_feedback");
    bool feedback = store.GetBool(feedbackId,true);
    if (ImGui::Checkbox("显示练习命中反馈",&feedback)) store.SetBool(feedbackId,feedback);
    const char* names[] = {"Reactive · 不可预测 ADAD","PeekRT · 随机侧瞄准","PeekRT · 固定右侧简单反应"};
    const auto modeId = ImGui::GetID("practice_mode");
    SyncSelection(modeId,view.practicePresetRevision,static_cast<int>(view.practice.mode));
    auto mode = std::clamp(store.GetInt(modeId),0,2);
    if (ImGui::Combo("任务",&mode,names,IM_ARRAYSIZE(names))) store.SetInt(modeId,mode);
    if (mode == 2) Notice("固定右侧：不需移动准星，看到目标即点击。与随机侧分开统计。");
    const auto selection = static_cast<PracticeMode>(mode);
    ImGui::BeginDisabled(!view.input.packetQpc);
    if (ImGui::Button("开始练习")) cmd.emplace_back(StartSession{Activity::Practice,false,selection,feedback});
    ImGui::SameLine();
    if (ImGui::Button("开始无反馈基准")) cmd.emplace_back(StartSession{Activity::Benchmark,false,selection,false});
    ImGui::EndDisabled();
    if (ImGui::Button("观看 CausalTrackerV1 自动对照"))
        cmd.emplace_back(StartSession{Activity::Benchmark,false,PracticeMode::CausalDemo,false});
    Notice("自动对照仅为 ADAD 被动演示，不使用真人输入；无反馈基准不要求投票。");
}
} // namespace vrr::ui::detail
