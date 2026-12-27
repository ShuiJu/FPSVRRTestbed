#include "ConsolePanels.hpp"
#include "ConsoleWidgets.hpp"

namespace vrr::ui::detail {
using namespace app;

void PracticePanel(const WorkbenchView& view, CommandSink& cmd) {
    Section("瞄准练习");
    Notice("每轮前有 3 秒热身，全程使用人形干员靶，结束后自动统计成绩。");
    if (view.session.paused) {
        Notice("窗口切出后台已暂停，点击继续将重新开始新一轮。");
        if (ImGui::Button("继续练习")) cmd.emplace_back(ResumeSession{});
        if (ImGui::Button("结束练习")) cmd.emplace_back(CancelSession{});
        return;
    }
    if (!view.input.packetQpc) Notice("请保持窗口在前台，以接收原始鼠标输入。");
    auto& store = *ImGui::GetStateStorage();
    const auto feedbackId = ImGui::GetID("practice_feedback");
    bool feedback = store.GetBool(feedbackId,true);
    if (ImGui::Checkbox("显示命中反馈",&feedback)) store.SetBool(feedbackId,feedback);
    const char* names[] = {"急停变向追头（ADAD）","掩体拉枪（随机方向）","掩体拉枪（固定右侧）"};
    const auto modeId = ImGui::GetID("practice_mode");
    SyncSelection(modeId,view.practicePresetRevision,static_cast<int>(view.practice.mode));
    auto mode = std::clamp(store.GetInt(modeId),0,2);
    if (ImGui::Combo("任务",&mode,names,IM_ARRAYSIZE(names))) store.SetInt(modeId,mode);
    if (mode == 2) Notice("固定右侧模式：准星已预瞄出靶位，看到目标出现立即点击开火，成绩单独记录。");
    const auto selection = static_cast<PracticeMode>(mode);
    ImGui::BeginDisabled(!view.input.packetQpc);
    if (ImGui::Button("开始练习")) cmd.emplace_back(StartSession{Activity::Practice,false,selection,feedback});
    ImGui::SameLine();
    if (ImGui::Button("开始纯净基准")) cmd.emplace_back(StartSession{Activity::Benchmark,false,selection,false});
    ImGui::EndDisabled();
    if (ImGui::Button("自动跟枪演示"))
        cmd.emplace_back(StartSession{Activity::Benchmark,false,PracticeMode::CausalDemo,false});
    Notice("开始练习可显示实时命中提示；纯净基准全程隐藏提示专测成绩；自动跟枪演示由系统示范追头。");
}
} // namespace vrr::ui::detail
