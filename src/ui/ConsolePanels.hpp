#pragma once

#include "vrr/ui/DebugConsoleUI.hpp"

#include <limits>

struct ImVec2;

namespace vrr::ui::detail {

struct TabInfo {
    ConsoleTab id;
    const char* label;
    const char* title;
    const char* scrollId;
};

inline constexpr TabInfo kTabs[] = {
    {ConsoleTab::Waveform, "控制台", "日常测试控制台", "##waveform"},
    {ConsoleTab::Latency, "延迟", "同步与低延迟", "##latency"},
    {ConsoleTab::Scene, "测量", "光电测量与负载", "##scene"},
    {ConsoleTab::Score, "乐谱", "轨迹乐谱与录制", "##score"},
    {ConsoleTab::Blind, "盲测", "双盲对比测试", "##blind"},
};

struct WaveformEdits {
    // SliderScalar retains interaction state, not the value it wrote before mouse-up.
    double baseline = std::numeric_limits<double>::quiet_NaN();
    double avg = 0.0;

    double& Sync(double current) {
        if (baseline != current) avg = baseline = current;
        return avg;
    }
};

void LowLatencyControls(LatencyTabState& s);
void ScorePicker(ScoreTabState& s, ConsoleActions& actions);
void ScorePlaybackButtons(ScoreTabState& s, ConsoleActions& actions, const char* playLabel);
void MouseSensitivityControls(ScoreTabState& s);
void CameraControls(ConsoleState& s, ConsoleActions& actions);
void WaveformTab(ConsoleState& s, ConsoleActions& actions, WaveformEdits& edits, float scale);
void LatencyTab(LatencyTabState& s, float scale);
void WaveDetails(WaveformTabState& s, ConsoleActions& actions);
void LoadControls(WaveformTabState& s, ConsoleActions& actions);
void SceneTab(OsLttTabState& s, WaveformTabState& wave, ConsoleActions& actions, int viewportWidth, float scale);
void ScoreTab(ScoreTabState& s, ConsoleActions& actions, float scale);
bool BlindInProgress(core::BlindPhase phase);
void BlindTab(ConsoleState& s, ConsoleActions& actions, std::span<const core::ExperimentPreset> presets, float scale,
              const WorkbenchView&, CommandSink&, bool& preflight);
struct Ballot {
    core::BlindProtocol protocol;
    int completedRounds, totalRounds;
    int& choice;
    int& ratingA;
    int& ratingB;
};
void VoteModal(Ballot ballot, ConsoleActions& actions, ImVec2 display, bool newRound);
void BlindHudOverlay(const app::SubjectView& s, int segment, ImVec2 display, float scale);
void WorkbenchPanel(const WorkbenchView&, CommandSink&);
void PracticePanel(const WorkbenchView&, CommandSink&);
void PracticeHud(const WorkbenchView&, ImVec2 display);
void ReviewPanel(const WorkbenchView&, CommandSink&);
app::Page PageForTab(ConsoleTab);
std::optional<ConsoleTab> TabForPage(app::Page);

} // namespace vrr::ui::detail
