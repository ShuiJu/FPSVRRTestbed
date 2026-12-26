#include "ConsolePanels.hpp"
#include "ConsoleWidgets.hpp"

namespace vrr::ui::detail {

namespace {

constexpr const char* kLowLatencyLabels[] = {"关", "开", "Boost"};

} // namespace

void LowLatencyControls(LatencyTabState& s) {
    ImGui::PushID("lowLatency");
    ImGui::TextUnformatted("显卡低延迟");
    ImGui::BeginDisabled(!s.telemetry.supported);
    const bool nvidia = s.telemetry.vendor == latency::LowLatencyVendor::NvidiaReflex;
    EnumButtons(s.mode, kLowLatencyLabels, 4.5f, nvidia ? -1 : 2);
    ImGui::EndDisabled();
    ImGui::PopID();
}

void LatencyTab(LatencyTabState& s, float scale) {
    const auto& t = s.telemetry;
    if (BeginCard("##cardSync", "同步与定时", scale)) {
        ImGui::TextUnformatted("显示同步");
        EnumButtons(s.sync, kSyncShort, 4.0f);
        if (s.sync == core::SyncMode::Fixed_VSyncOff_Tearing) {
            char notice[256];
            std::snprintf(notice, sizeof(notice), "高频重复提交缓存帧（>%.0f Hz），维持最高刷新率并产生真实撕裂。", s.cap.refreshHz);
            Notice(notice, kWarning);
        }
        Notice("启用 VRR 还需在显卡控制面板中开启可变刷新率。");
        constexpr const char* pacing[] = {"相位锁定", "相对间隔"};
        EnumCombo("##pacing", "CPU 定时方式", s.pacing, pacing);
        ImGui::Text("校准唤醒余量 %.3f ms", s.wakeMarginMs);
    }
    EndCard();
    if (BeginCard("##cardTelemetry", "低延迟遥测 (Reflex / Anti-Lag 2)", scale)) {
        const char* vendor = t.vendor == latency::LowLatencyVendor::NvidiaReflex ? "NVIDIA Reflex" :
            t.vendor == latency::LowLatencyVendor::AmdAntiLag2 ? "AMD Anti-Lag 2" : "无";
        ImGui::TextWrapped("后端：%s · %s · 实际模式：%s", vendor,
                           t.supported ? "设备与驱动支持" : "当前设备或驱动不可用",
                           kLowLatencyLabels[static_cast<int>(t.mode)]);
        LowLatencyControls(s);
        if (ImGui::BeginTable("##markerMetrics", 2, ImGuiTableFlags_SizingStretchSame)) {
            ImGui::TableNextColumn();
            ImGui::Text("主动等待 %llu 次", static_cast<unsigned long long>(t.calledSleepCount));
            ImGui::TableNextColumn();
            ImGui::Text("闪光标记 %llu 次", static_cast<unsigned long long>(t.flashMarkerCount));
            ImGui::TableNextColumn();
            ImGui::Text("完整标记 %llu 帧", static_cast<unsigned long long>(t.completedMarkerFrames));
            ImGui::TableNextColumn();
            ImGui::TextColored(t.pairingViolationCount ? kWarning : kSubtle, "配对违规 %llu 次",
                               static_cast<unsigned long long>(t.pairingViolationCount));
            ImGui::EndTable();
        }
        Status(s.status);
    }
    EndCard();
    if (BeginCard("##cardPcl", "PC 延迟 (PCL)", scale)) {
        if (t.pclSamplesAvailable) {
            ImGui::TextWrapped("最近 %.3f ms · 平均 %.3f ms · P99 %.3f ms", t.lastPcLatencyMs,
                               t.meanPcLatencyMs, t.p99PcLatencyMs);
            PlotMs("##pcl", std::span<const double>(t.recentPcLatencyMs), 5.4f * ImGui::GetFontSize());
        } else {
            Notice("暂无 PCL 测量数据");
        }
    }
    EndCard();
    if (BeginCard("##cardAutoCap", "Reflex 自动限帧参考", scale)) {
        Notice("H 为显示器刷新率；此处为公式估算，并非驱动实测值。");
        if (std::isfinite(s.cap.refreshHz) && s.cap.refreshHz > 0.0) {
            ImGui::Text("H = %.2f Hz", s.cap.refreshHz);
            const auto formula = [](const char* label, double fps, double margin) {
                if (std::isfinite(fps) && fps > 0.0 && std::isfinite(margin)) {
                    ImGui::TextWrapped("%s：%.3f FPS · 余量 +%.3f ms", label, fps, margin);
                } else {
                    ImGui::TextDisabled("%s：不可用", label);
                }
            };
            formula("H - H² / 3600", s.cap.formula3600Fps, s.cap.margin3600Ms);
            formula("H - H² / 4096", s.cap.formula4096Fps, s.cap.margin4096Ms);
            Notice("帧时间余量 = 1000 / 限帧值 - 1000 / H");
        } else {
            Notice("刷新率不可用，无法估算。");
        }
    }
    EndCard();
}

} // namespace vrr::ui::detail
