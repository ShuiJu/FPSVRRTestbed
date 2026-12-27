#include "ConsolePanels.hpp"
#include "ConsoleWidgets.hpp"

namespace vrr::ui::detail {

namespace {

void OpticalControls(OsLttTabState& s, ConsoleActions& actions, int viewportWidth) {
    auto& f = s.flash;
    ImGui::Checkbox("启用光电测试", &f.enabled);
    ImGui::BeginDisabled(!f.enabled);
    actions.flash = AccentButton("手动触发闪光 (F)");
    ImGui::Checkbox("绘制准星", &f.drawCrosshair);
    if (ImGui::TreeNode("闪光块与准星位置")) {
        const int width = std::max(viewportWidth, 1);
        const int height = std::max(s.viewportHeight, 1);
        Notice("坐标以画面左上角为原点；请让光电探头对准闪光块。");
        IntegerField("##flashX", "闪光块 X（px）", f.x, 0, std::max(width - f.width, 0));
        IntegerField("##flashY", "闪光块 Y（px，-1 居中）", f.y, -1, std::max(height - f.height, 0));
        const int roomX = std::min(240, width - std::clamp(f.x, 0, width - 1));
        const int roomY = std::min(240, height - std::clamp(f.y, 0, height - 1));
        IntegerField("##flashW", "闪光块宽度（px）", f.width, std::min(80, roomX), roomX);
        IntegerField("##flashH", "闪光块高度（px）", f.height, std::min(80, roomY), roomY);
        DoubleSlider("##cooldown", "触发冷却", f.cooldownMs, 150.0, 300.0, "%.0f ms");
        ImGui::BeginDisabled(!f.drawCrosshair);
        IntegerField("##crosshairSize", "准星外半径（px）", f.crosshairSize,
                     std::max(f.crosshairGap + 1, 2), 128);
        IntegerField("##crosshairGap", "准星中心间隙（px）", f.crosshairGap, 0, f.crosshairSize - 1);
        IntegerField("##crosshairThickness", "准星线宽（px）", f.crosshairThickness, 1, 16);
        ImGui::EndDisabled();
        ImGui::TreePop();
    }
    ImGui::EndDisabled();
    ImGui::Checkbox("相机构图框 16:9（3×3 + 右中 3×3，快捷键 G）", &f.drawCameraGuide);
}

} // namespace

void SceneTab(OsLttTabState& s, WaveformTabState& wave, ConsoleActions& actions, int viewportWidth, float scale) {
    if (BeginCard("##cardOsltt", "OSLTT 光电延迟测试", scale)) OpticalControls(s, actions, viewportWidth);
    EndCard();
    if (BeginCard("##cardPresentMon", "PresentMon 5 秒采集", scale)) {
        ImGui::BeginDisabled(s.captureRunning);
        actions.capture = AccentButton(s.captureRunning ? "采集中…" : "启动 5 秒后台采集");
        ImGui::EndDisabled();
        if (ImGui::BeginTable("##captureMetrics", 2, ImGuiTableFlags_SizingStretchSame)) {
            ImGui::TableNextColumn();
            Metric("独立翻转占比", s.independentFlipRatio, "%", 100.0);
            ImGui::TableNextColumn();
            Metric("显示间隔标准差", s.displayStdDevMs, "ms");
            ImGui::TableNextColumn();
            Metric("动画总误差", s.animationErrorMs, "ms");
            ImGui::TableNextColumn();
            Metric("平均等待显示", s.untilDisplayedMs, "ms");
            ImGui::EndTable();
        }
        ImGui::BeginDisabled(!s.captureAvailable || s.captureRunning);
        ButtonRow exports(6.0f, 2);
        actions.exportCsv = exports.Button("导出 CSV");
        actions.exportJson = exports.Button("导出 JSON");
        ImGui::EndDisabled();
        Notice("以上为系统抓帧统计的翻转与显示数据，可搭配光电探头核对屏幕实际刷新。");
        Status(s.status);
    }
    EndCard();
    if (BeginCard("##cardLoad", "负载与卡顿注入", scale)) LoadControls(wave, actions);
    EndCard();
    if (BeginCard("##cardWaveDetails", "", scale)) {
        ImGui::PushID("waveDetails");
        if (ImGui::CollapsingHeader("波形详情与进阶算法")) WaveDetails(wave, actions);
        ImGui::PopID();
    }
    EndCard();
}

} // namespace vrr::ui::detail
