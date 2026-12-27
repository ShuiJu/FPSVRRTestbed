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
    if (BeginCard("##cardQueue", "帧队列与输出状态", scale)) {
        const auto& q = s.queue;
        const auto policyLabel = [](std::string_view token) -> const char* {
            if (token == "early1") return "帧首等待（1 帧）";
            if (token == "deep2") return "连续排队（2 帧 · 自由排队）";
            if (token == "deep3") return "连续排队（3 帧 · 自由排队）";
            return "旧式帧末等待";
        };
        const auto keepLabel = [](core::KeepAlive mode) -> const char* {
            switch (mode) {
            case core::KeepAlive::Budgeted: return "预算保活";
            case core::KeepAlive::Legacy5x: return "旧式保活";
            default: return "关闭";
            }
        };
        ImGui::TextWrapped("队列策略：%s · 排队上限：设定 %u / 实际 %u 帧（三缓冲）",
                           policyLabel(core::QueuePolicyName(q.policy)),
                           q.policy.maxLatency, q.maxLatencyReadback);
        if (q.appInterval) ImGui::Text("最近同步间隔（SyncInterval）= %u", *q.appInterval);
        else Notice("等待首帧提交记录");
        const auto& keep = q.keepAlive;
        ImGui::TextWrapped("高刷保活：%s · 尝试 %llu / 成功 %llu / 出错 %llu / 跳过 %llu",
                           keepLabel(keep.mode), static_cast<unsigned long long>(keep.attempts),
                           static_cast<unsigned long long>(keep.successes),
                           static_cast<unsigned long long>(keep.failures), static_cast<unsigned long long>(keep.skips));
        if (q.fixture == app::QueueEvidenceFixture::SimulatedDeep) {
            Notice("深队列示例（界面预览）", kWarning);
            ImGui::TextWrapped("连续排队（3 帧）/ 自由排队 · 上限 3/3 · 同步间隔 1 / 抓帧 0");
        }
        Notice("可在启动参数中切换旧式、帧首、2 帧或 3 帧排队；多帧排队适合显卡负载测试。");
    }
    EndCard();
    if (BeginCard("##cardSync", "同步与定时", scale)) {
        ImGui::TextUnformatted("显示同步");
        EnumButtons(s.sync, kSyncShort, 4.0f);
        if (s.sync == core::SyncMode::Fixed_VSyncOff_Tearing) {
            Notice("允许撕裂会立即输出新画面，开启保活后会持续重复提交以维持高刷。", kWarning);
        }
        Notice("启用 VRR 需同时在显卡控制面板中开启可变刷新率。");
        constexpr const char* pacing[] = {"相位锁定", "相对间隔"};
        EnumCombo("##pacing", "CPU 定时方式", s.pacing, pacing);
        ImGui::Text("定时提前唤醒 %.3f ms", s.wakeMarginMs);
    }
    EndCard();
    if (BeginCard("##cardTelemetry", "低延迟模式（Reflex / Anti-Lag 2）", scale)) {
        const char* vendor = t.vendor == latency::LowLatencyVendor::NvidiaReflex ? "NVIDIA Reflex" :
            t.vendor == latency::LowLatencyVendor::AmdAntiLag2 ? "AMD Anti-Lag 2" : "待检测";
        ImGui::TextWrapped("低延迟技术：%s · %s · 当前档位：%s", vendor,
                           t.supported ? "已就绪" : "需要支持 Reflex 或 Anti-Lag 2 的显卡与驱动",
                           kLowLatencyLabels[static_cast<int>(t.mode)]);
        LowLatencyControls(s);
        if (ImGui::BeginTable("##markerMetrics", 2, ImGuiTableFlags_SizingStretchSame)) {
            ImGui::TableNextColumn();
            ImGui::Text("延迟控制等待 %llu 次", static_cast<unsigned long long>(t.calledSleepCount));
            ImGui::TableNextColumn();
            ImGui::Text("闪光标记 %llu 次", static_cast<unsigned long long>(t.flashMarkerCount));
            ImGui::TableNextColumn();
            ImGui::Text("完整统计 %llu 帧", static_cast<unsigned long long>(t.completedMarkerFrames));
            ImGui::TableNextColumn();
            ImGui::TextColored(t.pairingViolationCount ? kWarning : kSubtle, "配对异常 %llu 次",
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
            Notice("等待 Reflex 输出延迟数据");
        }
    }
    EndCard();
    if (BeginCard("##cardAutoCap", "Reflex 自动限帧参考", scale)) {
        Notice("H 为显示器刷新率，以下为公式计算的建议限帧值。");
        if (std::isfinite(s.cap.refreshHz) && s.cap.refreshHz > 0.0) {
            ImGui::Text("H = %.2f Hz", s.cap.refreshHz);
            const auto formula = [](const char* label, double fps, double margin) {
                if (std::isfinite(fps) && fps > 0.0 && std::isfinite(margin)) {
                    ImGui::TextWrapped("%s：%.3f FPS · 余量 +%.3f ms", label, fps, margin);
                } else {
                    ImGui::TextDisabled("%s：待计算", label);
                }
            };
            formula("H - H² / 3600", s.cap.formula3600Fps, s.cap.margin3600Ms);
            formula("H - H² / 4096", s.cap.formula4096Fps, s.cap.margin4096Ms);
            Notice("帧时间余量 = 1000 / 限帧值 - 1000 / H");
        } else {
            Notice("取得显示器刷新率后自动计算。");
        }
    }
    EndCard();
}

} // namespace vrr::ui::detail
