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
    if (diagnostic && BeginCard("##cardPacketQpc", "高精度鼠标输入与乐谱信息", scale)) {
        Status(s.scoreKind);
        Notice(s.packetStatus.c_str());
        const auto& r = s.rate;
        if (ImGui::BeginTable("##packetRates", 4, ImGuiTableFlags_SizingStretchSame)) {
            const char* labels[] = {"填写回报率", "平均回报率", "移动时回报率", "硬件回报率"};
            const double values[] = {r.configuredHz, r.observedPacketHz, r.activeReportHz, r.hardwarePollHz};
            for (int i = 0; i < 4; ++i) {
                ImGui::TableNextColumn(); ImGui::TextWrapped("%s", labels[i]);
                if (values[i] > 0) ImGui::Text("%.2f", values[i]); else ImGui::TextUnformatted("待采集");
            }
            ImGui::EndTable();
        }
        ImGui::TextWrapped("总事件 %llu · 移动 %llu · 同刻 %llu · 扎堆 %llu · 长间隔 %llu · 丢包 %llu",
            static_cast<unsigned long long>(r.packetCount), static_cast<unsigned long long>(r.movingCount),
            static_cast<unsigned long long>(r.duplicateTicks), static_cast<unsigned long long>(r.bursts),
            static_cast<unsigned long long>(r.longGaps), static_cast<unsigned long long>(r.dropped));
        if (r.movingSpanHz > 0) {
            ImGui::TextWrapped("250 ms 窗口中位 %.1f Hz · 常见 %.1f-%.1f Hz · 全程 %.1f Hz",
                r.windowMedian, r.windowQ1, r.windowQ3, r.movingSpanHz);
        } else ImGui::TextUnformatted("250 ms 区间：待采集");
        if (r.histogramMaxUs > 0) {
            ImGui::TextWrapped("P50 / P95 (us): %.1f / %.1f", r.intervalP50Us, r.intervalP95Us);
            ImGui::TextWrapped("常见间隔 (us): %.1f / %.1f / %.1f", r.intervalModesUs[0], r.intervalModesUs[1], r.intervalModesUs[2]);
            ImGui::PlotHistogram("##packetIntervals",r.intervalHistogram.data(),
                static_cast<int>(r.intervalHistogram.size()),0,nullptr,0,FLT_MAX,{-FLT_MIN,50 * scale});
            ImGui::Text("%.1f us",r.histogramMinUs);
            char end[48];
            std::snprintf(end,sizeof(end),"%.1f us",r.histogramMaxUs);
            const auto right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
            ImGui::SameLine(std::max(ImGui::GetCursorPosX(),right - ImGui::CalcTextSize(end).x));
            ImGui::TextUnformatted(end);
        } else ImGui::TextUnformatted("输入间隔：待采集");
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
            ImGui::Checkbox("按录制原始帧对齐回放", &s.originalCuts);
        } else {
            constexpr const char* modes[] = {"平滑曲线", "逐包原始输入"};
            EnumCombo("##playMode", "回放插值方式", s.mode, modes);
            Field("模拟鼠标回报率");
            constexpr const char* rates[] = {"按原始回报率", "125 Hz", "250 Hz", "500 Hz", "1000 Hz"};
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
            ImGui::Checkbox("允许覆盖同名输出文件", &s.overwrite);
            CommitNumberInline("##configuredReportHz", s.configuredHz, 0.0, 100000.0, "%.0f Hz");
            ImGui::SameLine(); ImGui::TextUnformatted("鼠标回报率 Hz（填 0 跳过）");
            if (!s.legacyPath.empty()) Notice(s.legacyPath.c_str());
            ImGui::BeginDisabled(s.legacyPath.empty());
            actions.importLegacyScore = ImGui::Button("导入旧版轨迹");
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(s.bound);
            actions.bindLegacy = ImGui::Button("绑定当前视角升级乐谱");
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
