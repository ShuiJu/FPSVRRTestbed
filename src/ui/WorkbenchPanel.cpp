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
    ImGui::TextWrapped("输出 %u x %u / %.0f Hz", d.width, d.height, d.outputHz);
    if (d.actualFps > 0) ImGui::TextWrapped("目标 / 实得 %.0f / %.0f FPS", d.targetFps, d.actualFps);
    else ImGui::TextWrapped("目标 %.0f FPS / 实得待采样", d.targetFps);
    ImGui::TextWrapped("显示证据：%s", d.measured ? "已有显示采集" : "输出元数据，未实测");
    ImGui::TextWrapped("输入质量：%.*s", static_cast<int>(view.input.status.size()), view.input.status.data());
    ImGui::TextWrapped("报告：%.*s", static_cast<int>(view.reportPath.size()), view.reportPath.data());
    if (!view.presetDiff.empty()) ImGui::TextWrapped("%.*s", static_cast<int>(view.presetDiff.size()), view.presetDiff.data());
    if (view.session.pendingPreset) {
        const char* confirm = *view.session.pendingPreset == Preset::DarkSweep ? "传感器已就绪，应用" : "保留实际输出并应用";
        if (ImGui::Button(confirm)) cmd.emplace_back(ApplyPreset{*view.session.pendingPreset, true});
        if (ImGui::Button("取消预设")) cmd.emplace_back(UndoPreset{});
    } else if (view.session.canUndo && ImGui::Button("撤销预设")) cmd.emplace_back(UndoPreset{});
    Section("选择任务");
    struct Card { const char* title; const char* hint; Page page; };
    constexpr Card cards[] = {{"看节拍", "观察新内容节奏和帧间隔", Page::Wave},
        {"跟枪与回放", "打开、录制或回放乐谱", Page::Score},
        {"练习与基准", "独立追头练习，不需要作答", Page::Practice},
        {"盲测比较", "设置条件并检查资格", Page::Blind},
        {"光电与负载", "采集显示证据与触发闪白", Page::Measurement},
        {"查看结果", "复盘轨迹和已完成报告", Page::Review}};
    const int columns = ImGui::GetContentRegionAvail().x > 430 ? 2 : 1;
    const float width = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * (columns - 1.0f)) /
                        static_cast<float>(columns);
    for (int i = 0; i < IM_ARRAYSIZE(cards); ++i) {
        const auto& card = cards[i];
        if (i % columns != 0) ImGui::SameLine();
        if (ImGui::Button(card.title, {width, ImGui::GetFrameHeight() * 1.25f})) cmd.emplace_back(Navigate{card.page});
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", card.hint);
    }
    Section("可重现预设");
    Notice("版本 1 · 应用设置不会开始任务或覆盖乐谱。");
    if (ImGui::Button("Cadence300")) cmd.emplace_back(ApplyPreset{Preset::Cadence300});
    Notice("请求 540 Hz；300 Perfect / VRR / 近靶拟人锁。主指标为帧间隔；输出不符先确认。");
    if (ImGui::Button("ScoreCompare")) cmd.emplace_back(ApplyPreset{Preset::ScoreCompare});
    Notice("使用已选 v2 乐谱对齐真实、完美、拟人三轨；无绑定谱时不可比较。");
    ImGui::BeginDisabled(!view.gpuCalibrated);
    if (ImGui::Button("Queue35")) cmd.emplace_back(ApplyPreset{Preset::Queue35});
    ImGui::EndDisabled();
    Notice("需要 GPU 校准。3.5 ms 为负载目标；浅/深队列与 SDK 档位应分进程测量，不在页内热切。");
    ButtonRow presets(7,static_cast<int>(std::size(kPracticePresets))+1);
    for (const auto& preset : kPracticePresets) {
        if (presets.Button(preset.name)) cmd.emplace_back(ApplyPreset{preset.id});
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("v%u / %s / %s / %s",preset.version,preset.hardware,preset.metric,preset.restriction);
    }
    ImGui::BeginDisabled(!view.hasDisplayResult);
    if (presets.Button("DarkSweep")) cmd.emplace_back(ApplyPreset{Preset::DarkSweep});
    ImGui::EndDisabled();
    Notice("暗场闪烁需光电校准和 LFC 阈值复测；普通 Present 报告不等于面板测量。");
    ImGui::BeginDisabled();
    ImGui::Button("LFC 闪烁"); ImGui::SameLine(); ImGui::Button("轮询率 × FPS");
    ImGui::SameLine(); ImGui::Button("真固定对照");
    ImGui::EndDisabled();
    Notice("未验证线性光电 / 鼠标实际档位 / 真固定刷新；不以软件代理替代。");
    Section("SDR 均匀灰阶");
    Notice(core::kGrayCodeEvidence);
    Notice("关闭 HDR / 自适应亮度；Esc 或失焦退出，呈现期间无叠加。");
    ButtonRow gray(5, 3);
    for (int step = 1; step <= 3; ++step) {
        constexpr const char* names[] = {"码值 39", "码值 63", "码值 89"};
        if (gray.Button(names[step - 1])) cmd.emplace_back(StartSession{.activity = Activity::GrayField, .grayStep = step});
    }
    if (ImGui::Button("高级抽屉")) cmd.emplace_back(Navigate{Page::Wave});
    ImGui::SameLine();
    if (ImGui::Button("退出程序")) cmd.emplace_back(CloseRequested{});
}
} // namespace vrr::ui::detail
