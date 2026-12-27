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
    struct Card { const char* title; Page page; };
    constexpr Card cards[] = {
        {"帧率与画面设置", Page::Wave},
        {"录制与回放鼠标轨迹", Page::Score},
        {"瞄准练习", Page::Practice},
        {"双盲测试", Page::Blind},
        {"端到端延迟测量与手动卡顿触发测试", Page::Measurement},
        {"结果复盘", Page::Review},
    };
    for (const auto& card : cards) {
        if (ImGui::Button(card.title, {-FLT_MIN, ImGui::GetFrameHeight() * 1.25f}))
            cmd.emplace_back(Navigate{card.page});
    }
    Section("快捷预设");
    ImGui::BeginDisabled(!view.gpuCalibrated);
    if (ImGui::Button(view.gpuCalibrated ? "开启 3.5 ms 显卡负载压测" : "开启 3.5 ms 显卡负载压测（先完成显卡校准）", {-FLT_MIN, 0}))
        cmd.emplace_back(ApplyPreset{Preset::Queue35});
    ImGui::EndDisabled();
    for (const auto& preset : kPracticePresets) {
        if (ImGui::Button(preset.name, {-FLT_MIN, 0})) cmd.emplace_back(ApplyPreset{preset.id});
    }
    ImGui::BeginDisabled(!view.hasDisplayResult);
    if (ImGui::Button(view.hasDisplayResult ? "切换暗场测试光照" : "切换暗场测试光照（先完成 5 秒采集）", {-FLT_MIN, 0}))
        cmd.emplace_back(ApplyPreset{Preset::DarkSweep});
    ImGui::EndDisabled();
    Section("暗场灰阶测试");
    ButtonRow gray(5, 3);
    for (int step = 1; step <= 3; ++step) {
        constexpr const char* names[] = {"纯色暗灰 RGB 39", "纯色暗灰 RGB 63", "纯色暗灰 RGB 89"};
        if (gray.Button(names[step - 1])) cmd.emplace_back(StartSession{.activity = Activity::GrayField, .grayStep = step});
    }
    if (ImGui::Button(view.cameraGuide ? "关闭相机构图框 (G)" : "开启相机构图框 (G)"))
        cmd.emplace_back(ToggleCameraGuide{});
    ImGui::SameLine();
    if (ImGui::Button("退出程序")) cmd.emplace_back(CloseRequested{});
}
} // namespace vrr::ui::detail
