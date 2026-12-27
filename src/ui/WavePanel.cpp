#include "ConsolePanels.hpp"
#include "ConsoleWidgets.hpp"
#include "vrr/core/BuiltinCaptureSamples.hpp"

#include <climits>
#include <cstdint>
#include <iterator>

namespace vrr::ui::detail {

namespace {

void ReplaySource(WaveformTabState& s, ConsoleActions& actions) {
    const auto& samples = core::kBuiltinCaptureSamples;
    constexpr const char* labels[] = {"Async 240", "Async 457", "Reflex 457", "NV 240"};
    const auto& quickIndices = core::kLatestQuickSampleIndices;
    static_assert(IM_ARRAYSIZE(labels) == std::size(core::kLatestQuickSampleIndices));
    const char* preview = "选择内置样本…";
    for (const auto& sample : samples) {
        if (s.sourceLabel == sample.label) {
            preview = sample.label;
            break;
        }
    }
    ButtonRow row(5.4f, IM_ARRAYSIZE(labels));
    for (int i = 0; i < IM_ARRAYSIZE(labels); ++i) {
        const size_t index = quickIndices[i];
        if (row.Button(labels[i], s.sourceLabel == samples[index].label)) {
            actions.loadBuiltinSample = static_cast<int>(index);
        }
    }
    Field("全部内置实测样本（21 份）");
    if (ImGui::BeginCombo("##allBuiltinSamples", preview)) {
        for (int i = 0; i < static_cast<int>(std::size(samples)); ++i) {
            const bool selected = s.sourceLabel == samples[i].label;
            if (ImGui::Selectable(samples[i].label, selected)) actions.loadBuiltinSample = i;
            if (selected) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    ImGui::TextWrapped("%s · %zu 帧 · 平均 %.1f FPS · SD %.3f ms", s.sourceLabel.c_str(), s.sourceFrames,
                       s.stats.avgFps, s.stats.stdDevMs);
    if (ImGui::TreeNode("导入本地 CapFrameX / PresentMon 文件")) {
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##importPath", "CapFrameX / PresentMon 文件", s.importPath.data(), s.importPath.size());
        ImGui::BeginDisabled(s.importPath.front() == '\0');
        actions.importCapture = ImGui::Button("导入", {-FLT_MIN, 0});
        ImGui::EndDisabled();
        ImGui::TreePop();
    }
}

void FpsControls(WaveformTabState& s, ConsoleActions& actions, WaveformEdits& edits) {
    ButtonRow replay(7.5f, 2);
    if (replay.Button("设定目标帧率", !s.rawReplay) && s.rawReplay) actions.replayModeChanged = true;
    if (replay.Button("原样回放实测", s.rawReplay) && !s.rawReplay) actions.replayModeChanged = true;
    if (s.rawReplay) {
        ReplaySource(s, actions);
    } else {
        auto& o = s.options;
        auto& avgEdit = edits.Sync(o.targetAvgFps);
        if (SliderWithInput("##avgSlider", "##avgInput", "目标帧率（FPS）", avgEdit, 30.0, 1000.0,
                            "%.1f FPS", "%.1f", true) && avgEdit != o.targetAvgFps) {
            o.targetAvgFps = avgEdit;
            actions.applyFluctuationMode = s.fluctuationMode;
        }
        ImGui::TextUnformatted("波动模式（2026-12-25 CS2 实测）");
        if (EnumButtons(s.fluctuationMode, kFluctuationLabels, 4.5f)) actions.applyFluctuationMode = s.fluctuationMode;
        const auto& f = s.stats;
        if (s.fluctuationMode == core::FluctuationMode::Perfect) {
            ImGui::TextWrapped("完全恒定：每帧 %.3f ms · 1%% Low %.1f · 波动 0.000 ms", f.avgMs, f.low1P1Fps);
        } else {
            ImGui::TextWrapped("1%% Low %.1f · 1%% High %.1f FPS · 波动标准差 %.3f ms", f.low1P1Fps, f.high1Fps, f.stdDevMs);
        }
        const auto& e = s.envelope;
        if (e.willCapHit) {
            ImGui::TextColored(kWarning, "当前 %.1f Hz 刷新率下约 %.1f%% 帧会触顶", e.displayHz,
                               100.0 * e.estimatedCapHitRatio);
            const double safeFps = core::ComputeNonCappingFps(s.fluctuationMode, e.displayHz);
            char label[96];
            std::snprintf(label, sizeof(label), "降至刷新率安全上限 (%.1f FPS)", safeFps);
            actions.clampToCeiling = AccentButton(label);
        }
    }
    Status(s.status);
}

void DisplayControls(ConsoleState& s) {
    ImGui::TextUnformatted("显示同步");
    EnumButtons(s.latency.sync, kSyncShort, 4.0f);
    if (s.latency.sync == core::SyncMode::Fixed_VSyncOff_Tearing) {
        if (s.latency.queue.keepAlive.mode != core::KeepAlive::Off) {
            char notice[256];
            std::snprintf(notice, sizeof(notice), "高刷保活已开启：高频重复提交缓存帧（>%.0f Hz），维持最高刷新率并产生真实撕裂。", s.latency.cap.refreshHz);
            Notice(notice, kWarning);
        } else {
            Notice("允许撕裂会立即输出新画面；如需重复提交维持高刷，请在启动参数中开启保活。", kWarning);
        }
    }
    LowLatencyControls(s.latency);
    ImGui::TextUnformatted("靶场照明");
    constexpr const char* lighting[] = {"亮场", "暗场"};
    EnumButtons(s.osltt.lighting, lighting, 4.0f);

    auto& p = s.projection;
    ImGui::PushID("targetFaction");
    ImGui::TextUnformatted("干员靶型（CS2 默认）");
    ButtonRow factions(7.0f, core::kTargetFactionCount);
    for (const auto& faction : core::kTargetFactions) {
        if (factions.Button(faction.shortLabel, p.targetFaction == faction.id)) p.targetFaction = faction.id;
    }
    ImGui::PopID();
    ImGui::TextUnformatted("画面比例（垂直 FOV 锁定）");
    ButtonRow aspects(3.1f, core::kAspectRatioPresetCount);
    for (const auto& ratio : core::kAspectRatios) {
        if (aspects.Button(ratio.shortLabel, p.aspect == ratio.id)) p.aspect = ratio.id;
    }
    SliderWithInput("##cs2FovSlider", "##cs2FovInput", "CS2 FOV（4:3 基准）", p.cs2FovDeg,
                    core::kCs2MinFovDeg, core::kCs2MaxFovDeg, "%.1f°", "%.1f");
    const double displayAspect = p.viewportHeight > 0 ? static_cast<double>(p.viewportWidth) / p.viewportHeight
                                                      : core::kNativeMonitorAspect;
    const auto info = core::ComputeCs2ProjectionInfo(p.cs2FovDeg, p.aspect, displayAspect);
    ImGui::TextWrapped("垂直 %.1f° 锁定 · 水平 %.1f° · 横向 %.2f×", info.verticalFovDeg,
                      info.horizontalFovDeg, info.horizontalStretch);
    ImGui::Checkbox("相机构图框 16:9（3×3 + 右中 3×3，快捷键 G）", &s.osltt.flash.drawCameraGuide);
}

void FrameMonitor(WaveformTabState& s) {
    const auto& f = s.stats;
    ImGui::TextWrapped("平均 %.1f FPS · 1%% Low %.1f · 波动标准差 %.3f ms", f.avgFps, f.low1P1Fps, f.stdDevMs);
    ButtonRow plots(6.5f, 2);
    if (plots.Button("实时帧时间", !s.showPreviewPlot)) s.showPreviewPlot = false;
    if (plots.Button("波形预览", s.showPreviewPlot)) s.showPreviewPlot = true;
    const float height = 4.0f * ImGui::GetFontSize();
    if (!s.showPreviewPlot) {
        PlotMs("##live", s.liveMs, height, s.liveOffset, "等待实时帧时间样本");
        return;
    }
    const size_t count = std::min(size_t{400}, s.profile.size());
    const int maxOffset = static_cast<int>(std::min(s.profile.size() - count, static_cast<size_t>(INT_MAX - 400)));
    s.previewOffset = std::clamp(s.previewOffset, 0, maxOffset);
    if (maxOffset > 0) {
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::SliderInt("##previewOffset", &s.previewOffset, 0, maxOffset, "起始偏移 %d", kNoInput);
        if (ImGui::IsItemHovered() && ImGui::GetIO().KeyCtrl && ImGui::GetIO().MouseWheel != 0.0f) {
            ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
            const auto next = static_cast<int64_t>(s.previewOffset) -
                              static_cast<int>(ImGui::GetIO().MouseWheel * 40.0f);
            s.previewOffset = static_cast<int>(std::clamp<int64_t>(next, 0, maxOffset));
        }
    }
    PlotMs("##preview", s.profile.subspan(static_cast<size_t>(s.previewOffset), count), height);
}

} // namespace

void WaveformTab(ConsoleState& s, ConsoleActions& actions, WaveformEdits& edits, float scale) {
    const auto spacing = ImGui::GetStyle().ItemSpacing;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {spacing.x, spacing.y * 0.60f});
    if (BeginCard("##cardFps", "帧率与波动", scale)) FpsControls(s.wave, actions, edits);
    EndCard();
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) edits = {};
    if (BeginCard("##cardDisplay", "同步与画面", scale)) DisplayControls(s);
    EndCard();
    if (BeginCard("##cardCamera", "镜头动作", scale)) CameraControls(s, actions);
    EndCard();
    if (BeginCard("##cardMonitor", "实时帧时间", scale)) FrameMonitor(s.wave);
    EndCard();
    ImGui::PopStyleVar();
}

void WaveDetails(WaveformTabState& s, ConsoleActions& actions) {
    const auto& f = s.stats;
    if (f.count > 0) {
        ImGui::TextWrapped("1%% Low：P1 %.2f · 均值 %.2f · 积分 %.2f FPS",
                           f.low1P1Fps, f.low1AverageFps, f.low1IntegralFps);
        Notice("P1 取慢端分位；均值取最慢 1% 帧的平均帧时间；积分按最慢帧累计至总时长的 1%。");
        ImGui::TextWrapped("P01 / P50 / P99  %.3f / %.3f / %.3f ms", f.p01Ms, f.medianMs, f.p99Ms);
        ImGui::Text("相邻帧相关性  %.3f", f.acf1);
    } else {
        Notice("请先选择内置样本或导入帧时间文件");
    }
    Metric("频谱相似度 R", s.psdR, "");
    if (ImGui::TreeNode("高级参数")) {
        ImGui::BeginDisabled(s.rawReplay);
        auto& o = s.options;
        bool edited = NumberField("##minMs", "帧时间下限（ms）", o.minFrametimeMs,
                                  0.1, core::FpsToMs(o.targetHigh1Fps), "%.3f");
        edited |= NumberField("##maxMs", "帧时间上限（ms）", o.maxFrametimeMs,
                              core::FpsToMs(o.targetLow1Fps), 1000.0, "%.3f");
        constexpr int windows[] = {0, 101, 501, 1001};
        constexpr const char* labels[] = {"关闭", "101 帧", "501 帧", "1001 帧"};
        int window = static_cast<int>(std::lower_bound(std::begin(windows), std::end(windows) - 1,
                                                       o.detrendWindow) - std::begin(windows));
        Field("趋势平滑窗口");
        if (ImGui::Combo("##detrend", &window, labels, IM_ARRAYSIZE(labels))) {
            o.detrendWindow = windows[window];
            edited = true;
        }
        edited |= ImGui::Checkbox("抑制极端长帧（P99）", &o.winsorizeUpper);
        edited |= ImGui::Checkbox("抑制极端短帧（P01）", &o.winsorizeLower);
        edited |= NumberField("##rho", "波动延续系数", o.ar1Rho, -0.99, 0.99);
        edited |= CommitNumber("##seed", "随机种子", o.syntheticSeed, uint32_t{0},
                               (std::numeric_limits<uint32_t>::max)(), "%u");
        actions.profileChanged = edited;
        actions.generateAr = ImGui::Button("重新生成随机波动", {-FLT_MIN, 0});
        ImGui::EndDisabled();
        ImGui::TreePop();
    }
    Status(s.status);
}

void LoadControls(WaveformTabState& s, ConsoleActions& actions) {
    if (s.rawReplay) Notice("当前按导入帧时间原样回放。");
    ImGui::BeginDisabled(s.rawReplay);
    ButtonRow load(6.5f, 2);
    if (load.Button("CPU 限帧", s.rawReplay || !s.gpuBound)) s.gpuBound = false;
    if (load.Button("显卡压载", !s.rawReplay && s.gpuBound)) s.gpuBound = true;
    ImGui::BeginDisabled(!s.gpuBound);
    SliderWithInput("##gpuTargetSlider", "##gpuTargetInput", "目标显卡负载", s.gpuTargetMs,
                    0.5, 12.0, "%.2f ms", "%.2f");
    ImGui::EndDisabled();
    ImGui::Checkbox("转向特定角度时模拟掉帧（20°-65°）", &s.yawSector);
    ImGui::BeginDisabled(!s.yawSector);
    SliderWithInput("##fpsDropSlider", "##fpsDropInput", "掉帧幅度", s.fpsDropRatio,
                    0.0, 0.9, "%.2f", "%.2f");
    ImGui::EndDisabled();
    ImGui::TextUnformatted("手动触发卡顿");
    ButtonRow hitches(5.5f, 4);
    if (hitches.Button("12 ms")) actions.hitchMs = 12.0;
    if (hitches.Button("20 ms")) actions.hitchMs = 20.0;
    if (hitches.Button("33 ms")) actions.hitchMs = 33.0;
    if (hitches.Button("3 帧×4 ms")) {
        actions.hitchMs = 4.0;
        actions.hitchFrames = 3;
    }
    ImGui::EndDisabled();
}

} // namespace vrr::ui::detail
