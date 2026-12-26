#include "ConsolePanels.hpp"
#include "ConsoleWidgets.hpp"

#include <tuple>

namespace vrr::ui::detail {

namespace {

constexpr const char* kSyncLabels[] = {
    "VRR + VSync", "固定刷新 / 允许撕裂", "固定刷新 + VSync", "固定刷新 / Fast Sync（模拟）",
};
constexpr const char* kStabilityLabels[] = {"理想恒定", "紧凑抖动", "宽尾抖动", "自定义"};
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
        Notice("测试帧率与对照帧率至少需相差 1 FPS。", kWarning);
    }
    if (validFps && displayHz > 0.0 && std::max(s.fpsTest, s.fpsRef) > displayHz) {
        char warning[128];
        std::snprintf(warning, sizeof(warning), "至少一个目标帧率超过显示器刷新率（%.1f Hz），仍可开始。", displayHz);
        Notice(warning, kWarning);
    }
    return distinctFps;
}

void BlindConfig(BlindTabState& s, ConsoleActions& actions, std::span<const core::ExperimentPreset> presets,
                 TargetLockState& targetLock, const ScoreTabState& score, const FlickDemoState& flick,
                 const DisplayProjectionState& projection, const WorkbenchView& view, CommandSink& cmd, bool& preflight) {
    const auto settings = [&] { return std::tuple{s.comparisonKind, s.protocol, s.totalRounds, s.cameraMode,
        s.preset, s.useImportedWaveform, s.fpsTest, s.fpsRef, targetLock.target, targetLock.human,
        targetLock.speedScale, score.sensitivity, score.dpi, projection.aspect, projection.cs2FovDeg}; };
    const auto initial = settings();
    ImGui::TextUnformatted("对比维度");
    constexpr const char* comparisons[] = {"同步模式对比", "帧率对比"};
    EnumButtons(s.comparisonKind, comparisons, 7.5f);
    ImGui::TextUnformatted("试验协议");
    constexpr const char* protocols[] = {"2AFC · 双选偏好", "ABX · 匹配辨别"};
    EnumButtons(s.protocol, protocols, 8.0f);
    ImGui::TextUnformatted("试验轮数");
    ButtonRow rounds(4.0f, 2);
    if (rounds.Button("24", s.totalRounds == 24)) s.totalRounds = 24;
    if (rounds.Button("30", s.totalRounds == 30)) s.totalRounds = 30;
    ImGui::TextUnformatted("盲测镜头");
    constexpr const char* viewModes[] = {"乐谱横扫", "锁移动靶", "一次定位", "追头跟枪"};
    const auto previousCamera = s.cameraMode;
    if (EnumButtons(s.cameraMode, viewModes, 5.2f) && previousCamera == core::BlindCameraMode::TargetLock &&
        s.cameraMode != core::BlindCameraMode::TargetLock && targetLock.human) {
        targetLock.human = false;
        targetLock.status = "已解除拟人锁：盲测镜头已离开被动移动靶锁定。";
        s.status = targetLock.status;
    }
    if (s.cameraMode == core::BlindCameraMode::TargetLock) {
        ImGui::Checkbox("拟人不完美锁（同题共享轨迹）", &targetLock.human);
        ImGui::TextWrapped("继承：%s · 速度 %.2f×", core::GetMovingTargetDesc(targetLock.target).label,
                           targetLock.speedScale);
    } else if (s.cameraMode == core::BlindCameraMode::SingleFlick) {
        ImGui::TextWrapped("继承：%s · %.2f s · 加/减 %.2f:%.2f", core::GetStaticTargetDesc(flick.target).label,
                           flick.durationSec, flick.accelWeight, flick.decelWeight);
    } else if (s.cameraMode == core::BlindCameraMode::HeadTrack) {
        constexpr const char* targets[] = {"近距 5m", "中距 15m"};
        EnumButtons(targetLock.target, targets, 5.2f);
        DoubleSlider("##blindTargetSpeed", "移动速度", targetLock.speedScale, 0.25, 4.0, "%.2f×");
        ImGui::TextWrapped("CS2 灵敏度 %.3f · DPI %d · %.2f cm/360", score.sensitivity, score.dpi,
                           core::ComputeCs2CmPer360(score.dpi, score.sensitivity));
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
        const char* const names[] = {"Exp-1", "Exp-2", "Exp-3", "Exp-4", "Exp-5"};
        ButtonRow row(4.5f, IM_ARRAYSIZE(names));
        for (int i = 0; i < IM_ARRAYSIZE(names); ++i) {
            if (row.Button(names[i], s.preset == i)) s.preset = i;
        }
        const bool hasSource = !s.importedSourceName.empty();
        ImGui::BeginDisabled(!hasSource);
        ImGui::Checkbox("使用当前波形", &s.useImportedWaveform);
        ImGui::EndDisabled();
        if (!hasSource) Notice("当前没有实测波形；将使用实验预设。");

        const auto& preset = presets[static_cast<size_t>(s.preset)];
        const char* load = preset.gpuBound ? "GPU 满载" : "CPU 步调";
        if (hasSource && s.useImportedWaveform) {
            ImGui::TextWrapped("来源：%s · %s（%.1f FPS）· %s", s.importedSourceName.c_str(),
                               s.importedRawReplay ? "原样 1:1" : "保序映射", s.importedAvgFps, load);
        } else {
            ImGui::TextWrapped("目标 %.1f FPS · %s · %s", preset.targetAvgFps,
                               kStabilityLabels[static_cast<int>(preset.stability)], load);
        }
        const char* modeA = kSyncLabels[static_cast<int>(preset.modeA)];
        const char* modeB = kSyncLabels[static_cast<int>(preset.modeB)];
        if (preset.allowHitch) ImGui::TextWrapped("%s 对照 %s · 卡顿 %.0f ms", modeA, modeB, preset.hitchMs);
        else ImGui::TextWrapped("%s 对照 %s · 无注入卡顿", modeA, modeB);
    }
    Notice("每段测量前含 3 秒倒计时（移动靶固定在最左侧），含约 20% 对照轮。");
    if (!view.legacyLayout) {
        if (settings() != initial) preflight = false;
        Section("资格与锁定");
        const bool inputReady = s.cameraMode != core::BlindCameraMode::HeadTrack || view.input.packetQpc;
        if (!inputReady) Notice("追头盲测需要 PacketQpc 输入。", kWarning);
        Notice("正式播放关闭光电闪白与实时评分；条件表只在完成后揭盲。");
        if (ImGui::Button("先做独立追头练习")) { preflight = false; cmd.emplace_back(app::Navigate{app::Page::Practice}); }
        ImGui::Checkbox("已检查输入和光学设置，锁定条件", &preflight);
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
        ImGui::Text("已完成  %d / %d 轮", s.completedRounds, result.totalTrials);
        ImGui::TextWrapped("测试条件：%s", s.testConditionLabel.c_str());
        ImGui::TextWrapped("对照条件：%s", s.referenceConditionLabel.c_str());
        const auto& b = result.binomial;
        ImGui::Text("总计 %d 轮 · 正式 %d · 对照 %d", result.totalTrials, result.realTrials, result.catchTrials);
        ImGui::Text("对照轮比例  %.1f%%", result.catchRatio * 100.0);
        if (b.trials > 0) {
            ImGui::Text("命中率  %d / %d（%.1f%%）", b.successes, b.trials, b.accuracy * 100.0);
            ImGui::TextWrapped("精确二项检验  单侧 p = %.4g   %s", b.oneSidedP,
                               b.oneSidedP < 0.05 ? "显著（p < 0.05）" : "不显著（p ≥ 0.05）");
            ImGui::TextWrapped("双侧 p = %.4g   %s", b.twoSidedP,
                               b.significantTwoSided05 ? "显著（p < 0.05）" : "不显著");
            ImGui::Text("d'（2AFC 换算）  %.3f", result.dPrime);
        } else {
            Notice("无正式作答，无法检验。");
        }
        ImGui::Text("对照轮 B 选择比例  %.1f%%", result.orderBiasBRatio * 100.0);
        if (result.orderBiasWarning) Notice("注意：对照轮出现顺序偏差。", kWarning);
        if (result.hasTrackingSummary) {
            Section("追头跟枪（测试 vs 对照）");
            ImGui::TextWrapped("平均得分：%.1f vs %.1f（差值 %+.1f）", result.meanScoreTest, result.meanScoreRef,
                               result.meanScoreTest - result.meanScoreRef);
            ImGui::TextWrapped("平均锁头：%.1f%% vs %.1f%%", result.meanOnHeadPctTest, result.meanOnHeadPctRef);
            ImGui::TextWrapped("平均 RMS 误差：%.2f° vs %.2f°", result.meanRmsErrDegTest, result.meanRmsErrDegRef);
        }
        if (s.regression) {
            const auto& fit = *s.regression;
            ImGui::Text("线性回归  斜率 %.4g / 截距 %.4g", fit.slope, fit.intercept);
            ImGui::Text("r = %.4f   R² = %.4f", fit.r, fit.rSquared);
        } else {
            Notice("线性回归不可用：待采集动画误差关联数据。");
        }
        ButtonRow exports(6.0f, 2);
        actions.exportBlindCsv = exports.Button("导出 CSV");
        actions.exportBlindJson = exports.Button("导出 JSON");
    } else {
        Notice("完成试验后显示统计；作答期间不显示结果。");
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
