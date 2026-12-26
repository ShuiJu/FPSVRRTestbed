#include "TestHarness.hpp"
#include "vrr/app/SessionController.hpp"
#include "vrr/core/BlindTestController.hpp"

#include <windows.h>
#include <dxgi.h>

using namespace vrr::app;

VRR_TEST(session_controller, MutuallyExclusivePlansAndStaleResults) {
    SessionState idle;
    idle.config.targetFps = 240;
    const auto a = Reduce(idle, StartSession{Activity::Capture});
    VRR_CHECK(a.accepted && a.effect == Effect::Start && a.state.plan.config.targetFps == 240);
    VRR_CHECK(!Reduce(a.state, StartSession{Activity::Formal}).accepted);
    VRR_CHECK(!Reduce(a.state, ChooseFile{FileMode::OpenScore}).accepted);
    VRR_CHECK(!Reduce(a.state, EditSetting{{}}).accepted);
    const auto stopped = Reduce(a.state, CancelSession{});
    VRR_CHECK(stopped.effect == Effect::Stop && stopped.state.aborted && stopped.state.visible);
    const auto b = Reduce(stopped.state, StartSession{Activity::Formal});
    VRR_CHECK(b.state.sessionId != a.state.sessionId && b.state.plan.version > a.state.plan.version);
    VRR_CHECK(!Reduce(b.state, SessionFinished{a.state.sessionId}).accepted);
    VRR_CHECK(!Reduce(b.state, ObservePhase{a.state.sessionId, {PublicPhase::AwaitResponse}}).accepted);
}

VRR_TEST(session_controller, AnonymousVoteAndFocusAbort) {
    const auto formal = Reduce({}, StartSession{Activity::Formal}).state;
    for (const auto phase : {PublicPhase::Mask, PublicPhase::Countdown, PublicPhase::Play, PublicPhase::AwaitResponse}) {
        const auto observed = Reduce(formal, ObservePhase{formal.sessionId, {phase, 1, 2.5, true}}).state;
        const auto view = MakeSubjectView(observed);
        VRR_CHECK(view.phase == phase && view.ordinal == 1 && view.remaining == 2.5);
        auto aborted = Reduce(observed, CancelSession{});
        VRR_CHECK(aborted.effect == Effect::Stop && aborted.state.aborted && !aborted.state.hasResult);
        aborted = Reduce(observed, FocusLost{});
        VRR_CHECK(aborted.effect == Effect::Stop && MakeSubjectView(aborted.state).phase == PublicPhase::Invalid);
        VRR_CHECK(!Reduce(aborted.state, StartSession{Activity::Formal}).accepted);
        const auto toggle = Reduce(aborted.state, ToggleConsole{});
        VRR_CHECK(!toggle.accepted && toggle.state.visible && MakeSubjectView(toggle.state).phase == PublicPhase::Invalid);
        const auto restore = Reduce(aborted.state, Navigate{Page::Home});
        VRR_CHECK(restore.accepted && MakeSubjectView(restore.state).phase == PublicPhase::Idle);
        const auto vote = Reduce(observed, CastVote{0,7,0});
        VRR_CHECK(vote.accepted == (phase == PublicPhase::AwaitResponse));
        VRR_CHECK(!Reduce(vote.state, CastVote{0,7,0}).accepted);
    }
    VRR_CHECK(CommandPriority(CancelSession{}) < CommandPriority(FocusLost{}));
    VRR_CHECK(CommandPriority(FocusLost{}) < CommandPriority(CastVote{}));
    VRR_CHECK(CommandPriority(CastVote{}) < CommandPriority(StartSession{}));
    VRR_CHECK(CommandPriority(StartSession{}) < CommandPriority(EditSetting{}));
}

VRR_TEST(session_controller, PreserveDraftAndPausePractice) {
    const auto practice = Reduce({}, StartSession{Activity::Practice}).state;
    const auto paused = Reduce(practice, FocusLost{});
    VRR_CHECK(paused.state.paused && paused.state.visible && paused.effect == Effect::Pause);
    const auto resumed = Reduce(paused.state, ResumeSession{});
    VRR_CHECK(!resumed.state.paused && !resumed.state.visible && resumed.state.sessionId == practice.sessionId);
    const auto recording = Reduce({}, StartSession{Activity::Recording}).state;
    const auto stopped = Reduce(recording, CancelSession{});
    VRR_CHECK(stopped.effect == Effect::Stop && !stopped.state.discardPrompt);
    const auto draft = Reduce(stopped.state, DraftChanged{true}).state;
    VRR_CHECK(!Reduce(draft, StartSession{Activity::Recording}).accepted);
    const auto closing = Reduce(draft, CloseRequested{});
    VRR_CHECK(closing.state.discardPrompt && closing.effect != Effect::Exit);
    const auto keep = Reduce(closing.state, KeepDraft{});
    VRR_CHECK(keep.state.draftDirty && !keep.state.discardPrompt && keep.effect != Effect::Exit);
    VRR_CHECK(Reduce(closing.state, DiscardDraft{}).effect == Effect::Exit);
}

VRR_TEST(session_controller, PresetRetainsOutputAndCanUndo) {
    SessionState idle;
    idle.config.outputHz = 360;
    idle.config.targetFps = 220;
    const auto ask = Reduce(idle, ApplyPreset{Preset::Cadence300});
    VRR_CHECK(ask.state.pendingPreset && ask.state.config.targetFps == 220);
    VRR_CHECK(!Reduce(ask.state, StartSession{Activity::Formal}).accepted);
    const auto applied = Reduce(ask.state, ApplyPreset{Preset::Cadence300,true});
    VRR_CHECK(applied.effect == Effect::ApplyConfig && applied.state.config.outputHz == 360 &&
        applied.state.config.controlFps == 180 && applied.state.config.targetFps == 300 && applied.state.config.human);
    const auto restored = Reduce(applied.state, UndoPreset{});
    VRR_CHECK(restored.effect == Effect::ApplyConfig && restored.state.config.targetFps == 220);
}

VRR_TEST(session_controller, DarkSweepRequiresSensorConfirmation) {
    const auto pending = Reduce({}, ApplyPreset{Preset::DarkSweep});
    VRR_CHECK(pending.accepted && pending.effect == Effect::None && pending.state.pendingPreset == Preset::DarkSweep);
    const auto cancelled = Reduce(pending.state, UndoPreset{});
    VRR_CHECK(cancelled.accepted && !cancelled.state.pendingPreset && !cancelled.state.previousPreset);
    const auto applied = Reduce(pending.state, ApplyPreset{Preset::DarkSweep, true});
    VRR_CHECK(applied.effect == Effect::ApplyConfig && !applied.state.pendingPreset);
}

VRR_TEST(session_controller, FocusLossStopsRecordingButNotPassiveTasks) {
    for (const bool dirty : {false, true}) {
        auto recording = Reduce({}, StartSession{Activity::Recording}).state;
        recording = Reduce(recording, DraftChanged{dirty}).state;
        const auto stopped = Reduce(recording, FocusLost{});
        VRR_CHECK(stopped.accepted && stopped.effect == Effect::Stop && stopped.state.activity == Activity::Idle &&
            stopped.state.page == Page::Home && stopped.state.visible && stopped.state.draftDirty == dirty &&
            !stopped.state.discardPrompt);
    }
    for (auto passive : {Activity::Playback, Activity::Capture}) {
        const auto active = Reduce({}, StartSession{passive}).state;
        const auto blur = Reduce(active, FocusLost{});
        VRR_CHECK(blur.accepted && blur.effect == Effect::None && blur.state.activity == passive &&
            blur.state.sessionId == active.sessionId && blur.state.visible == active.visible);
    }
}

VRR_TEST(session_controller, CloseRecordingPromptsOnlyForActualDraft) {
    const auto recording = Reduce({}, StartSession{Activity::Recording}).state;
    const auto stopping = Reduce(recording, CloseRequested{});
    VRR_CHECK(stopping.effect == Effect::Stop && !stopping.state.discardPrompt);
    VRR_CHECK(Reduce(stopping.state, CloseRequested{}).effect == Effect::Exit);
    const auto flushed = Reduce(stopping.state, DraftChanged{true}).state;
    const auto closing = Reduce(flushed, CloseRequested{});
    VRR_CHECK(closing.state.discardPrompt && closing.effect != Effect::Exit);
}

VRR_TEST(session_controller, ScoreCompareLeavesPresetUndoIntact) {
    SessionState idle;
    idle.page = Page::Wave;
    const auto noBackup = Reduce(idle, ApplyPreset{Preset::ScoreCompare});
    VRR_CHECK(noBackup.effect == Effect::ReviewScore && !noBackup.state.previousPreset && noBackup.state.page == Page::Wave);
    const auto preset = Reduce(idle, ApplyPreset{Preset::Cadence300, true}).state;
    const auto review = Reduce(Reduce(preset, Navigate{Page::Review}).state, ApplyPreset{Preset::ScoreCompare});
    const auto undone = Reduce(review.state, UndoPreset{});
    VRR_CHECK(review.effect == Effect::ReviewScore && undone.effect == Effect::ApplyConfig &&
        undone.state.page == Page::Wave && !undone.state.previousPreset && !undone.state.config.human);
}

VRR_TEST(session_controller, SamePracticePresetStillAdvancesUiRevision) {
    const auto first = Reduce({},ApplyPreset{Preset::PeekRT});
    const auto second = Reduce(first.state,ApplyPreset{Preset::PeekRT});
    VRR_CHECK(first.state.config.practiceMode == PracticeMode::PeekAcquisition);
    VRR_CHECK(second.state.config.practiceMode == first.state.config.practiceMode);
    VRR_CHECK(second.state.practicePresetRevision > first.state.practicePresetRevision);
    const auto reactive = Reduce(second.state,ApplyPreset{Preset::Reactive});
    const auto undone = Reduce(reactive.state,UndoPreset{});
    VRR_CHECK(undone.state.config.practiceMode == PracticeMode::PeekAcquisition);
    VRR_CHECK(undone.state.practicePresetRevision > reactive.state.practicePresetRevision);
}

VRR_TEST(session_controller, blind_present_distinguishes_occlusion_and_failure) {
    using vrr::core::MissingReason;
    VRR_CHECK(BlindPresentMissingReason(S_OK) == MissingReason::None);
    VRR_CHECK(BlindPresentMissingReason(S_FALSE) == MissingReason::None);
    VRR_CHECK(BlindPresentMissingReason(DXGI_STATUS_OCCLUDED) == MissingReason::FocusLost);
    VRR_CHECK(BlindPresentMissingReason(DXGI_ERROR_DEVICE_REMOVED) == MissingReason::DeviceError);
}
