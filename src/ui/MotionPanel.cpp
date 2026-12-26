#include "ConsolePanels.hpp"
#include "ConsoleWidgets.hpp"

namespace vrr::ui::detail {

namespace {

constexpr const char* kCameraLabels[] = {"自由视角", "锁移动靶 (L)", "一次定位 (K)", "乐谱回放"};

} // namespace

void CameraControls(ConsoleState& s, ConsoleActions& actions) {
    const auto modeChanged = EnumButtons(s.uiCameraMode, kCameraLabels, 6.8f);
    if (modeChanged) {
        s.targetLock.enabled = s.uiCameraMode == UiCameraMode::TargetLock;
        s.targetSpeedDraft.reset();
        switch (s.uiCameraMode) {
        case UiCameraMode::FreeAim:
            s.score.freeAim = true;
            actions.stopScore = true;
            actions.stopFlick = s.flick.running;
            break;
        case UiCameraMode::TargetLock:
            break;
        case UiCameraMode::SingleFlick:
            s.score.freeAim = false;
            actions.stopScore = true;
            break;
        case UiCameraMode::ScorePlayback:
            s.score.freeAim = false;
            actions.stopFlick = s.flick.running;
            break;
        }
    }
    constexpr const char* targets[] = {"近距 5 m", "中距 15 m"};
    Status(s.targetLock.status);
    switch (s.uiCameraMode) {
    case UiCameraMode::FreeAim:
        Notice("按 F1 / Tab 隐藏控制台后，鼠标控制视角、WASD 移动。");
        break;
    case UiCameraMode::TargetLock: {
        ImGui::PushID("camLock");
        auto& lock = s.targetLock;
        EnumButtons(lock.target, targets, 5.2f);
        double draft = s.targetSpeedDraft.value_or(lock.speedScale);
        bool dragging = false;
        if (SliderWithInput("##targetSpeedSlider", "##targetSpeedInput", "移动速度", draft,
                            0.25, 4.0, "%.2f×", "%.2f", true, &dragging)) {
            lock.speedScale = draft;
        }
        if (dragging) s.targetSpeedDraft = draft;
        else s.targetSpeedDraft.reset();
        ImGui::Checkbox("拟人不完美锁（仅被动正弦演示）", &lock.human);
        ImGui::TextWrapped(lock.human ? "目标 X %.2f m · Yaw %.1f° · Pitch %.1f° · 固定眼位" :
                           "目标 X %.2f m · Yaw %.1f° · Pitch %.1f° · 可用 WASD 看视差",
                           lock.liveTargetX, lock.liveYawDeg, lock.livePitchDeg);
        ImGui::PopID();
        break;
    }
    case UiCameraMode::SingleFlick: {
        ImGui::PushID("camFlick");
        auto& flick = s.flick;
        SliderWithInput("##flickDurSlider", "##flickDurInput", "定位时间（秒）", flick.durationSec,
                        0.10, 3.00, "%.2f s", "%.2f");
        EnumButtons(flick.target, targets, 5.2f);
        if (ImGui::BeginTable("##flickWeights", 2, ImGuiTableFlags_SizingStretchSame)) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextWrapped("加速倍率");
            ImGui::TableNextColumn();
            ImGui::TextWrapped("减速倍率");
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            CommitNumberInline("##accel", flick.accelWeight, 0.25, 10.0, "%.2f");
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            CommitNumberInline("##decel", flick.decelWeight, 0.25, 10.0, "%.2f");
            ImGui::EndTable();
        }
        ImGui::Checkbox("循环播放", &flick.loop);
        const auto k = core::ComputeFlickKinematics({flick.target, flick.durationSec, flick.accelWeight,
                                                   flick.decelWeight, 0.5, 1.0});
        ImGui::TextWrapped("位移 %.1f° · 加速 %.0f ms / 减速 %.0f ms · 峰值 %.0f°/s", k.totalAngleDeg,
                           k.accelTimeSec * 1000.0, k.decelTimeSec * 1000.0, k.peakSpeedDegPerSec);
        if (ImGui::BeginTable("##flickActions", 2, ImGuiTableFlags_SizingStretchSame)) {
            ImGui::TableNextColumn();
            actions.triggerFlick = AccentButton(flick.running ? "重新定位 (K)" : "开始一次定位 (K)");
            ImGui::TableNextColumn();
            actions.stopFlick = ImGui::Button("复位视角", {-FLT_MIN, 0}) || actions.stopFlick;
            ImGui::EndTable();
        }
        Status(flick.status);
        ImGui::PopID();
        break;
    }
    case UiCameraMode::ScorePlayback:
        ImGui::PushID("camScore");
        ScorePicker(s.score, actions);
        ScorePlaybackButtons(s.score, actions, "倒计时回放 (Space)");
        Notice("录制或导入 .vrrscore 请前往「乐谱」页。");
        Status(s.score.status);
        ImGui::PopID();
        break;
    }
    ImGui::Separator();
    MouseSensitivityControls(s.score);
}

} // namespace vrr::ui::detail
