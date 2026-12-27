#include "ConsolePanels.hpp"
#include "vrr/core/StudyReport.hpp"
#include "ConsoleWidgets.hpp"

namespace vrr::ui::detail {
using namespace app;

Page PageForTab(ConsoleTab tab) {
    constexpr Page pages[] = {Page::Wave, Page::Latency, Page::Measurement, Page::Score, Page::Blind};
    return pages[static_cast<int>(tab)];
}
std::optional<ConsoleTab> TabForPage(Page page) {
    for (const auto& tab : kTabs) if (PageForTab(tab.id) == page) return tab.id;
    return {};
}

void WorkbenchPanel(const WorkbenchView& view, CommandSink& cmd) {
    const auto& d = view.display;
    ImGui::TextWrapped("当前屏幕 %u x %u · %.0f Hz", d.width, d.height, d.outputHz);
    if (d.actualFps > 0) ImGui::TextWrapped("目标 %.0f FPS · 当前 %.0f FPS", d.targetFps, d.actualFps);
    else ImGui::TextWrapped("目标 %.0f FPS · 正在统计", d.targetFps);
    ImGui::TextWrapped("显示抓帧：%s", d.measured ? "已完成" : "待采集");
    ImGui::TextWrapped("输入状态：%.*s", static_cast<int>(view.input.status.size()), view.input.status.data());
    ImGui::TextWrapped("报告目录：%.*s", static_cast<int>(view.reportPath.size()), view.reportPath.data());
    if (!view.presetDiff.empty()) ImGui::TextWrapped("%.*s", static_cast<int>(view.presetDiff.size()), view.presetDiff.data());
    if (view.session.pendingPreset) {
        const char* confirm = *view.session.pendingPreset == Preset::DarkSweep ? "传感器已就绪，启用暗场" : "按当前刷新率应用";
        if (ImGui::Button(confirm)) cmd.emplace_back(ApplyPreset{*view.session.pendingPreset, true});
        if (ImGui::Button("取消预设")) cmd.emplace_back(UndoPreset{});
    } else if (view.session.canUndo && ImGui::Button("撤销预设")) cmd.emplace_back(UndoPreset{});
    Section("选择任务");
    struct Card { const char* title; const char* hint; Page page; };
    constexpr Card cards[] = {
        {"帧率与画面", "调目标帧率、波动曲线、同步模式和靶场视野", Page::Wave},
        {"录制与回放", "录制鼠标轨迹、导入或回放 .vrrscore 乐谱", Page::Score},
        {"瞄准练习", "掩体拉枪与急停追头练习，全人形靶实时计分", Page::Practice},
        {"双盲测试", "隐藏条件盲测，对比同步模式或高低帧率的手感", Page::Blind},
        {"光电与负载", "测光电延迟、5 秒抓帧采集与显卡负载压测", Page::Measurement},
        {"结果复盘", "查看练习成绩、跟枪对比曲线与历史报告", Page::Review},
    };
    const int columns = ImGui::GetContentRegionAvail().x > 430 ? 2 : 1;
    if (ImGui::BeginTable("##taskCards", columns, ImGuiTableFlags_SizingStretchSame)) {
        for (int i = 0; i < IM_ARRAYSIZE(cards); ++i) {
            const auto& card = cards[i];
            ImGui::TableNextColumn();
            if (ImGui::Button(card.title, {-FLT_MIN, ImGui::GetFrameHeight() * 1.25f}))
                cmd.emplace_back(Navigate{card.page});
            Notice(card.hint);
        }
        ImGui::EndTable();
    }
    Section("快捷预设");
    Notice("点一下自动配好参数，随时可撤销。");
    if (ImGui::Button("300 FPS 流畅度对比")) cmd.emplace_back(ApplyPreset{Preset::Cadence300});
    Notice("设为 300 FPS 恒定帧率、VRR 和近距人形靶跟枪，方便看画面流畅度。");
    if (ImGui::Button("乐谱三轨对比")) cmd.emplace_back(ApplyPreset{Preset::ScoreCompare});
    Notice("把当前录制的鼠标轨迹、完美锁头和拟人跟枪叠在一起对比。");
    ImGui::BeginDisabled(!view.gpuCalibrated);
    if (ImGui::Button("3.5 ms 显卡负载延迟")) cmd.emplace_back(ApplyPreset{Preset::Queue35});
    ImGui::EndDisabled();
    Notice("开启 3.5 ms 显卡负载压测，观察高负载下的延迟表现（完成显卡校准后可用）。");
    for (const auto& preset : kPracticePresets) {
        if (ImGui::Button(preset.name)) cmd.emplace_back(ApplyPreset{preset.id});
        char desc[256];
        std::snprintf(desc, sizeof(desc), "%s，记录%s。", preset.hardware, preset.metric);
        Notice(desc);
    }
    ImGui::BeginDisabled(!view.hasDisplayResult);
    if (ImGui::Button("暗场测试光照")) cmd.emplace_back(ApplyPreset{Preset::DarkSweep});
    ImGui::EndDisabled();
    Notice("切到低亮度暗场，配合光电探头测暗部响应（完成 5 秒采集后可用）。");
    Section("暗场灰阶测试");
    Notice(core::kGrayCodeEvidence);
    Notice("建议先关闭 HDR 与自动亮度；展示期间保持纯色画面，按 Esc 返回。");
    ButtonRow gray(5, 3);
    for (int step = 1; step <= 3; ++step) {
        constexpr const char* names[] = {"灰阶 39", "灰阶 63", "灰阶 89"};
        if (gray.Button(names[step - 1])) cmd.emplace_back(StartSession{.activity = Activity::GrayField, .grayStep = step});
    }
    if (ImGui::Button(view.cameraGuide ? "关闭相机构图框 (G)" : "开启相机构图框 (G)"))
        cmd.emplace_back(ToggleCameraGuide{});
    if (ImGui::Button("更多面板")) cmd.emplace_back(Navigate{Page::Wave});
    ImGui::SameLine();
    if (ImGui::Button("退出程序")) cmd.emplace_back(CloseRequested{});
}
} // namespace vrr::ui::detail
