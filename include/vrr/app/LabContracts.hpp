#pragma once
#include <optional>

#include "vrr/core/RepeatSchedule.hpp"
#include "vrr/core/TrialSchedule.hpp"

#include <cstdint>
#include <variant>

namespace vrr::core { enum class MissingReason; }

namespace vrr::app {

core::MissingReason BlindPresentMissingReason(int32_t hr);

enum class Activity { Idle, Formal, Practice, Benchmark, Capture, Recording, Playback, GrayField };
using core::PublicPhase;
using core::SubjectView;
enum class Page { Home, Wave, Latency, Measurement, Score, Blind, Practice, Review };
enum class Preset { Cadence300, ScoreCompare, Queue35, DarkSweep, PeekRT, Reactive };
enum class PracticeMode { Reactive, PeekAcquisition, PeekSimple, CausalDemo };
struct PracticePreset { Preset id; unsigned version; const char* name; PracticeMode mode;
    const char* hardware; const char* metric; const char* restriction; };
inline constexpr PracticePreset kPracticePresets[] = {
    {Preset::PeekRT, 1, "掩体拉枪练习", PracticeMode::PeekAcquisition, "人形靶从掩体后急停拉出", "反应时间 / 首发命中", "按距离与出现方向分组记录"},
    {Preset::Reactive, 1, "急停变向追头", PracticeMode::Reactive, "人形靶随机左右急停变向", "锁头率 / 平均偏差 / 转向追回", "实时记录玩家手动跟枪表现"},
};
// Read-only evidence fixture; never a request to change a live chain.
enum class QueueEvidenceFixture { None, SimulatedDeep };
struct KeepAliveEvidence {
    core::KeepAlive mode = core::KeepAlive::Off;
    uint64_t attempts = 0, successes = 0, failures = 0, skips = 0;
};
enum class FileMode { OpenScore, SaveScore, SelectSavePath, OpenWave };

struct LabConfig {
    double outputHz = 0;
    double targetFps = 300;
    double gpuMs = 3.5;
    double controlFps = 0;
    bool perfect = false;
    bool human = false;
    bool requestVrr = false;
    PracticeMode practiceMode = PracticeMode::Reactive;
};
struct SessionPlan { uint64_t version = 0; Activity activity = Activity::Idle; LabConfig config; };
struct ApplyPreset { Preset preset; bool confirmed = false; };
struct UndoPreset {};
struct EditSetting { LabConfig config; };
struct StartSession { Activity activity; bool flick = false;
    std::optional<PracticeMode> practiceMode{}; bool hitFeedback = true; int grayStep = 0; };
struct CancelSession {};
struct FocusLost {};
struct ResumeSession {};
struct CastVote { int choice; int ratingA; int ratingB; };
struct ChooseFile { FileMode mode; };
struct FileClosed {};
enum class ReportKind { All, Study, Other };
struct SaveReport { ReportKind kind = ReportKind::All; };
struct ToggleConsole {};
struct ToggleCameraGuide {};
struct Navigate { Page page; };
struct CloseRequested {};
struct KeepDraft {};
struct DiscardDraft {};
struct DraftChanged { bool dirty; };
struct ObservePhase { uint64_t sessionId; SubjectView subject; };
struct SessionFinished { uint64_t sessionId; bool success = true; };
using LabCommand = std::variant<ApplyPreset, UndoPreset, EditSetting, StartSession, CancelSession, FocusLost,
    ResumeSession, CastVote, ChooseFile, FileClosed, SaveReport, ToggleConsole, ToggleCameraGuide, Navigate, CloseRequested,
    KeepDraft, DiscardDraft, DraftChanged, ObservePhase, SessionFinished>;

// Lower is more urgent. Preserve arrival order within one priority band.
enum class Priority { Safety, Focus, Answer, Start, Edit };
Priority CommandPriority(const LabCommand& command);

} // namespace vrr::app
