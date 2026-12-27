#include "ConsolePanels.hpp"
#include "ConsoleWidgets.hpp"

#include <tuple>

namespace vrr::ui::detail {

namespace {

constexpr const char* kSyncLabels[] = {
    "VRR + VSync", "固定刷新 + 允许撕裂", "固定刷新 + VSync", "固定刷新 + Fast Sync（模拟）",
};
constexpr const char* kStabilityLabels[] = {"完全恒定", "轻微波动", "剧烈波动", "自定义"};
bool BlindFrameRateConfig(BlindTabState& s, double displayHz) {
    constexpr struct {
        const char* label;
        double test;
        double ref;
    } pairs[] = {{"240 vs 360", 360.0, 240.0}, {"240 vs 480", 480.0, 240.0}, {"300 vs 540", 540.0, 300.0}};
    int pairIndex = -1;
    ButtonRow quickPairs(6.6f, IM_ARRAYSIZE(pairs));
    for (int i = 0; i < IM_ARRAYSIZE(pairs); ++i) {
        const auto& pair = pairs[i];
        if (quickPairs.Button(pair.label, s.fpsTest == pair.test && s.fpsRef == pair.ref)) pairIndex = i;
    }
    if (ImGui::BeginTable("##blindFps", 2, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextWrapped("测试帧率 (FPS)");
        ImGui::TableNextColumn();
        ImGui::TextWrapped("对照帧率 (FPS)");
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(-FLT_MIN);
        CommitNumberInline("##blindFpsTest", s.fpsTest, 30.0, 1000.0, "%.2f");
        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(-FLT_MIN);
        CommitNumberInline("##blindFpsRef", s.fpsRef, 30.0, 1000.0, "%.2f");
        ImGui::EndTable();
    }
    // Apply after any input commits on blur so a selected pair wins over the previous draft.
    if (pairIndex >= 0) {
        s.fpsTest = pairs[pairIndex].test;
        s.fpsRef = pairs[pairIndex].ref;
    }
    ImGui::TextUnformatted("共用同步模式");
    EnumButtons(s.fpsSharedSync, kSyncShort, 4.0f);
    ImGui::TextUnformatted("共用波动模式");
    EnumButtons(s.fpsFluctuationMode, kFluctuationLabels, 4.5f);

    const bool validFps = std::isfinite(s.fpsTest) && std::isfinite(s.fpsRef);
    const bool distinctFps = validFps && std::abs(s.fpsTest - s.fpsRef) >= 1.0;
    if (!validFps) {
        Notice("请输入有效的测试帧率和对照帧率。", kWarning);
    } else if (!distinctFps) {
        Notice("请让测试帧率与对照帧率相差至少 1 FPS。", kWarning);
    }
    if (validFps && displayHz > 0.0 && std::max(s.fpsTest, s.fpsRef) > displayHz) {
        char warning[128];
        std::snprintf(warning, sizeof(warning), "当前目标帧率高于显示器刷新率（%.1f Hz），可直接开始测试。", displayHz);
        Notice(warning, kWarning);
    }
    return distinctFps;
}

void BlindConfig(BlindTabState& s, ConsoleActions& actions, std::span<const core::ExperimentPreset> presets,
                 TargetLockState& targetLock, const ScoreTabState& score, const FlickDemoState& flick,
                 const DisplayProjectionState& projection, const WorkbenchView& view, CommandSink& cmd, bool& preflight) {
    const auto settings = [&] { return std::tuple{s.comparisonKind, s.protocol, s.totalRounds, s.cameraMode,
        s.preset, s.activeCohort, s.minimumEffect, s.useImportedWaveform, s.fpsTest, s.fpsRef, targetLock.target, targetLock.human,
        targetLock.speedScale, score.sensitivity, score.dpi, projection.aspect, projection.cs2FovDeg}; };
    const auto initial = settings();
    ImGui::TextUnformatted("对比维度");
    constexpr const char* comparisons[] = {"同步模式对比", "帧率对比"};
    EnumButtons(s.comparisonKind, comparisons, 7.5f);
    ImGui::TextUnformatted("轮次方案");
    ButtonRow rounds(5.5f, 3);
    if (rounds.Button("标准 24 轮", s.totalRounds == 24)) s.totalRounds = 24;
    if (rounds.Button("进阶 30 轮", s.totalRounds == 30)) s.totalRounds = 30;
    if (rounds.Button("热身 4 轮", s.totalRounds < 8)) s.totalRounds = 4;
    Notice("24 / 30 轮用于正式双盲对比，4 轮适合快速熟悉流程。");
    ImGui::TextUnformatted("盲测任务");
    constexpr const char* viewModes[] = {"自动横扫", "自动锁靶", "自动甩枪", "手跟移动靶", "掩体拉枪", "急停追头"};
    const auto previousCamera = s.cameraMode;
    if (EnumButtons(s.cameraMode, viewModes, 5.2f)) s.minimumEffect = 0;
    if (previousCamera == core::BlindCameraMode::TargetLock && s.cameraMode != core::BlindCameraMode::TargetLock && targetLock.human) {
        targetLock.human = false;
        targetLock.status = "已切换为当前镜头模式，退出拟人跟枪演示。";
        s.status = targetLock.status;
    }
    if (s.cameraMode == core::BlindCameraMode::TargetLock) {
        ImGui::Checkbox("拟人跟枪（每题 A/B 路线一致）", &targetLock.human);
        ImGui::TextWrapped("沿用靶场：%s · 速度 %.2f×", core::GetMovingTargetDesc(targetLock.target).label,
                           targetLock.speedScale);
    } else if (s.cameraMode == core::BlindCameraMode::SingleFlick) {
        ImGui::TextWrapped("沿用靶场：%s · %.2f 秒 · 加减速 %.2f:%.2f", core::GetStaticTargetDesc(flick.target).label,
                           flick.durationSec, flick.accelWeight, flick.decelWeight);
    } else if (s.cameraMode == core::BlindCameraMode::HeadTrack) {
        constexpr const char* targets[] = {"近距 5m", "中距 15m"};
        EnumButtons(targetLock.target, targets, 5.2f);
        DoubleSlider("##blindTargetSpeed", "移动速度", targetLock.speedScale, 0.25, 4.0, "%.2f×");
        ImGui::TextWrapped("CS2 灵敏度 %.3f · DPI %d · %.2f cm/360", score.sensitivity, score.dpi,
                           core::ComputeCs2CmPer360(score.dpi, score.sensitivity));
    }
    const bool activeTask = s.cameraMode == core::BlindCameraMode::CoverPeek || s.cameraMode == core::BlindCameraMode::ReactiveADAD;
    if (activeTask) {
        s.protocol = core::BlindProtocol::TwoAFC;
        Notice("每段生成同难度的随机路线：掩体拉枪点射露头人形靶，急停追头持续锁头。");
        constexpr const char* cohorts[] = {"路线顺序 1", "路线顺序 2"};
        ImGui::Combo("路线顺序", &s.activeCohort, cohorts, IM_ARRAYSIZE(cohorts));
    } else {
        ImGui::TextUnformatted("作答方式");
        constexpr const char* protocols[] = {"二选一（选更流畅的）", "三段对比（判断 X 同 A 或 B）"};
        EnumButtons(s.protocol, protocols, 8.0f);
    }
    ImGui::TextWrapped("画面：CS2 FOV %.1f° · %s · %s", projection.cs2FovDeg,
                       core::GetAspectRatioDesc(projection.aspect).shortLabel,
                       core::GetTargetFactionDesc(projection.targetFaction).shortLabel);
    bool canStart = true;
    if (s.comparisonKind == core::BlindComparisonKind::FrameRate) {
        ImGui::TextUnformatted("帧率组合");
        canStart = BlindFrameRateConfig(s, presets[0].displayHz);
    } else {
        ImGui::TextUnformatted("实验预设");
        const char* const names[] = {"恒定·VSync", "轻抖·撕裂", "剧抖·撕裂", "卡顿·VSync", "压载·Fast"};
        ButtonRow row(6.2f, IM_ARRAYSIZE(names));
        for (int i = 0; i < IM_ARRAYSIZE(names); ++i) {
            if (row.Button(names[i], s.preset == i)) s.preset = i;
        }
        const bool hasSource = !s.importedSourceName.empty();
        ImGui::BeginDisabled(!hasSource);
        ImGui::Checkbox("使用当前波形", &s.useImportedWaveform);
        ImGui::EndDisabled();
        if (!hasSource) Notice("当前使用内置实验预设波形，导入本地帧时间后可切换使用。");

        const auto& preset = presets[static_cast<size_t>(s.preset)];
        const char* load = preset.gpuBound ? "显卡压载" : "CPU 限帧";
        if (hasSource && s.useImportedWaveform) {
            ImGui::TextWrapped("来源：%s · %s（%.1f FPS）· %s", s.importedSourceName.c_str(),
                               s.importedRawReplay ? "原样回放" : "按目标帧率缩放", s.importedAvgFps, load);
        } else {
            ImGui::TextWrapped("目标 %.1f FPS · %s · %s", preset.targetAvgFps,
                               kStabilityLabels[static_cast<int>(preset.stability)], load);
        }
        const char* modeA = kSyncLabels[static_cast<int>(preset.modeA)];
        const char* modeB = kSyncLabels[static_cast<int>(preset.modeB)];
        if (preset.allowHitch) ImGui::TextWrapped("%s 对比 %s · 含随机卡顿与对照轮次", modeA, modeB);
        else ImGui::TextWrapped("%s 对比 %s · 平稳帧时间", modeA, modeB);
    }
    Notice("全部轮次完成后统一揭晓结果。");
    if (!view.legacyLayout) {
        Section("开始前检查");
        const bool onHead = s.cameraMode == core::BlindCameraMode::HeadTrack || s.cameraMode == core::BlindCameraMode::ReactiveADAD;
        ImGui::TextUnformatted(onHead ? "关注的最小差距（锁头率 %）" : "关注的最小差距（比例 0~1）");
        double minimum = s.minimumEffect > 0 ? s.minimumEffect : core::DefaultStudyMinimum(s.cameraMode);
        if (CommitNumberInline("##studyMinimum", minimum, .001, onHead ? 100. : 1., "%.3f")) s.minimumEffect = minimum;
        if (settings() != initial) preflight = false;
        const bool inputReady = (!activeTask && s.cameraMode != core::BlindCameraMode::HeadTrack) || view.input.packetQpc;
        if (!inputReady) Notice("手动瞄准任务需保持窗口在前台，以接收原始鼠标输入。", kWarning);
        const auto selected = presets.empty() ? nullptr : &presets[static_cast<std::size_t>(
            std::clamp(s.preset, 0, static_cast<int>(presets.size()) - 1))];
        const bool syncCompare = s.comparisonKind == core::BlindComparisonKind::SyncMode;
        const bool gpuReady = !syncCompare || !selected || !selected->gpuBound || view.gpuCalibrated;
        const auto tears = [](core::SyncMode mode) { return mode == core::SyncMode::Fixed_VSyncOff_Tearing; };
        const bool needsTearing = syncCompare ? selected && (tears(selected->modeA) || tears(selected->modeB)) : tears(s.fpsSharedSync);
        const bool syncReady = !needsTearing || view.tearingAvailable;
        if (!gpuReady) Notice("当前预设需要先完成显卡负载校准。", kWarning);
        if (!syncReady) Notice("当前环境需要显卡与显示器开启撕裂支持。", kWarning);
        canStart = canStart && gpuReady && syncReady;
        Notice("正式测试期间保持纯画面展示，全部完成后自动揭晓条件并生成报告。");
        if (ImGui::Button("去瞄准练习热身")) { preflight = false; cmd.emplace_back(app::Navigate{app::Page::Practice}); }
        ImGui::Checkbox("已核对设置，准备开始盲测", &preflight);
        canStart = canStart && inputReady && preflight;
    }
    ImGui::BeginDisabled(!canStart);
    actions.startBlind = AccentButton("开始正式盲测");
    ImGui::EndDisabled();
    if (actions.startBlind) preflight = false;
    Status(s.status);
}

void BlindResults(const BlindTabState& s, ConsoleActions& actions) {
    if (s.result) {
        const auto& result = *s.result;
        ImGui::Text("已锁定 · 共 %d 题 · 跳过/中断 %d", result.totalTrials, result.missing);
        ImGui::TextWrapped("测试条件：%s", s.testConditionLabel.c_str());
        ImGui::TextWrapped("对照条件：%s", s.referenceConditionLabel.c_str());
        const auto& b = result.binomial;
        if (result.practice) Notice("本次为热身体验轮次，用于熟悉双盲流程。");
        if (b.trials > 0) ImGui::Text("%s：%d / %d（%.1f%%）", s.protocol == core::BlindProtocol::ABX ?
            "X 匹配正确" : "偏好测试条件", b.successes, b.trials, b.accuracy * 100.0);
        Notice("以上为本次双盲测试的实际选择记录。");
        ImGui::Text("校验轮：同为测试 %d · 同为对照 %d · 空靶 %d", result.sameTest, result.sameReference, result.noTarget);
        actions.exportBlindCsv = AccentButton("导出 CSV + JSON");
    } else {
        Notice("全部轮次完成后在此查看汇总结果。");
    }
}

} // namespace

bool BlindInProgress(core::BlindPhase phase) {
    return phase != core::BlindPhase::Idle && phase != core::BlindPhase::Complete;
}

void BlindTab(ConsoleState& s, ConsoleActions& actions, std::span<const core::ExperimentPreset> presets, float scale,
              const WorkbenchView& view, CommandSink& cmd, bool& preflight) {
    if (BlindInProgress(s.blind.phase)) return;
    const auto spacing = ImGui::GetStyle().ItemSpacing;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {spacing.x, spacing.y * 0.75f});
    if (BeginCard("##cardBlindConfig", "盲测配置", scale)) {
        BlindConfig(s.blind, actions, presets, s.targetLock, s.score, s.flick, s.projection, view, cmd, preflight);
    }
    EndCard();
    if (BeginCard("##cardBlindResults", "盲测结果与导出", scale)) BlindResults(s.blind, actions);
    EndCard();
    ImGui::PopStyleVar();
}

} // namespace vrr::ui::detail
