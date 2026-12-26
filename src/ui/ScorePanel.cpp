#include "ConsolePanels.hpp"
#include "ConsoleWidgets.hpp"

namespace vrr::ui::detail {

void ScorePicker(ScoreTabState& s, ConsoleActions& actions) {
    constexpr const char* builtins[] = {"跟枪平移", "急停甩枪", "横移锁头", "负载扇区横扫"};
    Field("内建动作乐谱");
    actions.selectScore = ImGui::Combo("##builtins", &s.builtin, builtins, IM_ARRAYSIZE(builtins));
}

void ScorePlaybackButtons(ScoreTabState& s, ConsoleActions& actions, const char* playLabel) {
    if (ImGui::BeginTable("##playActions", 2, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextColumn();
        ImGui::BeginDisabled(s.recording || !s.canPlay || s.fixture != 0);
        actions.playScore = AccentButton(playLabel);
        ImGui::EndDisabled();
        ImGui::TableNextColumn();
        actions.stopScore = ImGui::Button("停止并复位", {-FLT_MIN, 0});
        ImGui::EndTable();
    }
}

void MouseSensitivityControls(ScoreTabState& s) {
    ImGui::PushID("mouseSens");
    ImGui::BeginDisabled(s.recording);
    if (ImGui::BeginTable("##mouseInputs", 2, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextColumn();
        ImGui::TextWrapped("鼠标灵敏度");
        ImGui::TableNextColumn();
        ImGui::TextWrapped("鼠标 DPI");
        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(-FLT_MIN);
        CommitNumberInline("##sens", s.sensitivity, 0.001, 100.0, "%.3f");
        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(-FLT_MIN);
        CommitNumberInline("##dpi", s.dpi, 1, 100000, "%d");
        ImGui::EndTable();
    }
    ImGui::EndDisabled();
    if (ImGui::BeginTable("##mouseCalc", 2, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextColumn();
        ImGui::TextColored(kSubtle, "等效 CS2 eDPI");
        ImGui::TableNextColumn();
        ImGui::TextColored(kSubtle, "等效 cm/360");
        ImGui::TableNextColumn();
        ImGui::TextColored(kAccent, "%.1f", core::ComputeCs2Edpi(s.dpi, s.sensitivity));
        ImGui::TableNextColumn();
        ImGui::TextColored(kAccent, "%.2f cm", core::ComputeCs2CmPer360(s.dpi, s.sensitivity));
        ImGui::EndTable();
    }
    ImGui::PopID();
}

void ScoreTab(ScoreTabState& s, ConsoleActions& actions, float scale) {
    const bool diagnostic = !s.packetStatus.empty();
    if (diagnostic && BeginCard("##cardPacketQpc", "逐包 QPC / 乐谱证据", scale)) {
        Status(s.scoreKind);
        Notice(s.packetStatus.c_str());
        const auto& r = s.rate;
        if (ImGui::BeginTable("##packetRates", 4, ImGuiTableFlags_SizingStretchSame)) {
            const char* labels[] = {"配置 Hz", "观测包 Hz", "活动报告 Hz", "物理 USB Hz"};
            const double values[] = {r.configuredHz, r.observedPacketHz, r.activeReportHz, r.hardwarePollHz};
            for (int i = 0; i < 4; ++i) {
                ImGui::TableNextColumn(); ImGui::TextWrapped("%s", labels[i]);
                if (values[i] > 0) ImGui::Text("%.2f", values[i]); else ImGui::TextUnformatted("未知");
            }
            ImGui::EndTable();
        }
        ImGui::TextWrapped("包 %llu / 移动 %llu | 重复 tick %llu | 突发 %llu | 长间隔 %llu | 丢失 %llu",
            static_cast<unsigned long long>(r.packetCount), static_cast<unsigned long long>(r.movingCount),
            static_cast<unsigned long long>(r.duplicateTicks), static_cast<unsigned long long>(r.bursts),
            static_cast<unsigned long long>(r.longGaps), static_cast<unsigned long long>(r.dropped));
        if (r.movingSpanHz > 0) {
            ImGui::TextWrapped("250 ms 中位 %.1f Hz；IQR %.1f–%.1f Hz；活动全段 %.1f Hz",
                r.windowMedian, r.windowQ1, r.windowQ3, r.movingSpanHz);
        } else ImGui::TextUnformatted("250 ms 统计：未知");
        if (r.histogramMaxUs > 0) {
            ImGui::TextWrapped("P50 / P95 (us): %.1f / %.1f", r.intervalP50Us, r.intervalP95Us);
            ImGui::TextWrapped("众峰 (us): %.1f / %.1f / %.1f", r.intervalModesUs[0], r.intervalModesUs[1], r.intervalModesUs[2]);
            ImGui::PlotHistogram("##packetIntervals",r.intervalHistogram.data(),
                static_cast<int>(r.intervalHistogram.size()),0,nullptr,0,FLT_MAX,{-FLT_MIN,50 * scale});
            ImGui::Text("%.1f us",r.histogramMinUs);
            char end[48];
            std::snprintf(end,sizeof(end),"%.1f us",r.histogramMaxUs);
            const auto right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
            ImGui::SameLine(std::max(ImGui::GetCursorPosX(),right - ImGui::CalcTextSize(end).x));
            ImGui::TextUnformatted(end);
        } else ImGui::TextUnformatted("输入间隔：未知");
    }
    if (diagnostic) EndCard();
    if (BeginCard("##cardScorePlay", "内建乐谱与回放", scale)) {
        ScorePicker(s, actions);
        constexpr const char* descriptions[] = {
            "平滑平移，检查跟枪时的运动清晰度。", "模拟入点后急停并甩枪。",
            "横向移动时保持瞄准高度。", "横扫负载扇区，观察降帧过渡。",
        };
        Notice(descriptions[s.builtin]);
        if (s.bound) {
            ImGui::Checkbox("原始帧前缀（否则按事件时刻）", &s.originalCuts);
        } else {
            constexpr const char* modes[] = {"平滑样条", "原始离散计数"};
            EnumCombo("##playMode", "回放采样方式", s.mode, modes);
            Field("虚拟采样率");
            constexpr const char* rates[] = {"原始采样（关闭）", "125 Hz", "250 Hz", "500 Hz", "1000 Hz"};
            constexpr int hz[] = {0, 125, 250, 500, 1000};
            int index = 0;
            for (int i = 1; i < IM_ARRAYSIZE(hz); ++i) if (s.downsampleHz == hz[i]) index = i;
            char customHz[32];
            const char* current = rates[index];
            if (index == 0 && s.downsampleHz > 0) {
                std::snprintf(customHz, sizeof(customHz), "%d Hz", s.downsampleHz);
                current = customHz;
            }
            if (ImGui::BeginCombo("##rate", current)) {
                for (int i = 0; i < IM_ARRAYSIZE(hz); ++i) {
                    if (ImGui::Selectable(rates[i], s.downsampleHz == hz[i])) s.downsampleHz = hz[i];
                }
                ImGui::EndCombo();
            }
        }
        ScorePlaybackButtons(s, actions, "倒计时 1.0 s 回放");
    }
    EndCard();
    if (BeginCard("##cardScoreFiles", "鼠标录制与文件", scale)) {
        MouseSensitivityControls(s);
        actions.recordScore = AccentButton(s.recording ? "停止录制" : "开始录制");
        Field(".vrrscore 文件路径（UTF-8）");
        if (ImGui::InputText("##scorePath", s.path.data(), s.path.size())) s.overwrite = false;
        if (diagnostic) {
            if (!s.resolvedPath.empty()) Notice(s.resolvedPath.c_str());
            ImGui::BeginDisabled(s.fixture != 0);
            actions.browseScore = ImGui::Button("选择路径…");
            if (actions.browseScore) s.overwrite = false;
            ImGui::SameLine();
            ImGui::Checkbox("确认覆盖目标文件（不能覆盖导入源）", &s.overwrite);
            CommitNumberInline("##configuredReportHz", s.configuredHz, 0.0, 100000.0, "%.0f Hz");
            ImGui::SameLine(); ImGui::TextUnformatted("设备配置率（0 = 未知）");
            if (!s.legacyPath.empty()) Notice(s.legacyPath.c_str());
            ImGui::BeginDisabled(s.legacyPath.empty());
            actions.importLegacyScore = ImGui::Button("只读导入旧位置");
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(s.bound);
            actions.bindLegacy = ImGui::Button("按当前镜头/靶手动配准为新副本");
            ImGui::EndDisabled();
            ImGui::EndDisabled();
        }
        ButtonRow files(6.5f, 2);
        ImGui::BeginDisabled(s.path.front() == '\0');
        actions.saveScore = files.Button(s.recording ? "停止并保存" : "保存");
        ImGui::BeginDisabled(s.recording);
        actions.loadScore = files.Button("载入");
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        Status(s.status);
    }
    EndCard();
}

} // namespace vrr::ui::detail
