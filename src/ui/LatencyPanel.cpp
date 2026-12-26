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
    if (BeginCard("##cardQueue", "帧准入 · 启动固定", scale)) {
        const auto& q = s.queue;
        const auto name = core::QueuePolicyName(q.policy);
        const auto gate = core::GateName(q.policy.gate);
        ImGui::TextWrapped("当前 %s / %s · 请求 %u / DXGI 回读 %u（3 缓冲）",
                           name.data(), gate.data(), q.policy.maxLatency, q.maxLatencyReadback);
        if (q.appInterval) ImGui::Text("最近真实调用 appInterval = %u · PM 未关联", *q.appInterval);
        else Notice("尚无 Present 实参 · PM 未关联");
        const auto& keep = q.keepAlive;
        ImGui::TextWrapped("保活 %s · 尝试 %llu / 成功 %llu / 失败 %llu / 跳过 %llu（应用侧）",
                           core::KeepAliveName(keep.mode), static_cast<unsigned long long>(keep.attempts),
                           static_cast<unsigned long long>(keep.successes),
                           static_cast<unsigned long long>(keep.failures), static_cast<unsigned long long>(keep.skips));
        if (q.fixture == app::QueueEvidenceFixture::SimulatedDeep) {
            Notice("模拟示例（并非实测，不改变当前链）", kWarning);
            ImGui::TextWrapped("deep3 / NoExplicitWait · 请求/回读 3/3 · appInterval=1 / PM=0（模拟差异）");
        }
        Notice("下次启动：--queue-policy legacy / early1 / deep2 / deep3；深档仅限 GPU 负载限时运行。");
    }
    EndCard();
    if (BeginCard("##cardSync", "同步与定时", scale)) {
        ImGui::TextUnformatted("显示同步");
        EnumButtons(s.sync, kSyncShort, 4.0f);
        if (s.sync == core::SyncMode::Fixed_VSyncOff_Tearing) {
            Notice("允许撕裂不保证有裂线；重复提交与物理扫描率是不同的观测。", kWarning);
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
