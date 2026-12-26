#pragma once
#include <optional>

#include "vrr/core/RepeatSchedule.hpp"

#include <cstdint>
#include <variant>

namespace vrr::app {

enum class Activity { Idle, Formal, Practice, Benchmark, Capture, Recording, Playback };
enum class PublicPhase { Idle, Mask, Countdown, Play, AwaitResponse, Invalid };
enum class Page { Home, Wave, Latency, Measurement, Score, Blind, Practice, Review };
enum class Preset { Cadence300, ScoreCompare, Queue35, DarkSweep, PeekRT, Reactive };
enum class PracticeMode { Reactive, PeekAcquisition, PeekSimple, CausalDemo };
struct PracticePreset { Preset id; unsigned version; const char* name; PracticeMode mode;
    const char* hardware; const char* metric; const char* restriction; };
inline constexpr PracticePreset kPracticePresets[] = {
    {Preset::PeekRT, 1, "PeekRT", PracticeMode::PeekAcquisition, "前台逐包输入", "分深度 RT / 首发", "仅代理时钟；不合并固定侧与随机侧"},
    {Preset::Reactive, 1, "Reactive", PracticeMode::Reactive, "前台逐包输入", "On-Head / RMS / 恢复", "真人不叠加自动跟枪"},
};
// Read-only evidence fixture; never a request to change a live chain.
enum class QueueEvidenceFixture { None, SimulatedDeep };
struct KeepAliveEvidence {
    core::KeepAlive mode = core::KeepAlive::Off;
    uint64_t attempts = 0, successes = 0, failures = 0, skips = 0;
};
enum class FileMode { OpenScore, SaveScore, SelectSavePath, OpenWave };

// The only projection used by the subject HUD. Remaining time is read from the
// experiment, never advanced by the session reducer.
struct SubjectView {
    PublicPhase phase = PublicPhase::Idle;
    int ordinal = 0;
    double remaining = 0;
    bool crosshair = false;
};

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
    std::optional<PracticeMode> practiceMode{}; bool hitFeedback = true; };
struct CancelSession {};
struct FocusLost {};
struct ResumeSession {};
struct CastVote { int choice; int ratingA; int ratingB; };
struct ChooseFile { FileMode mode; };
struct FileClosed {};
struct SaveReport {};
struct ToggleConsole {};
struct Navigate { Page page; };
struct CloseRequested {};
struct KeepDraft {};
struct DiscardDraft {};
struct DraftChanged { bool dirty; };
struct ObservePhase { uint64_t sessionId; SubjectView subject; };
struct SessionFinished { uint64_t sessionId; bool success = true; };
using LabCommand = std::variant<ApplyPreset, UndoPreset, EditSetting, StartSession, CancelSession, FocusLost,
    ResumeSession, CastVote, ChooseFile, FileClosed, SaveReport, ToggleConsole, Navigate, CloseRequested,
    KeepDraft, DiscardDraft, DraftChanged, ObservePhase, SessionFinished>;

// Lower is more urgent. Preserve arrival order within one priority band.
enum class Priority { Safety, Focus, Answer, Start, Edit };
Priority CommandPriority(const LabCommand& command);

} // namespace vrr::app
