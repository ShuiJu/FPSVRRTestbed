#pragma once

#include "vrr/app/LabContracts.hpp"
#include <optional>
#include <string_view>

namespace vrr::app {

struct SessionState {
    SessionPlan plan;
    LabConfig config;
    struct PresetSnapshot { LabConfig config; Page page; };
    std::optional<PresetSnapshot> previousPreset;
    SubjectView subject;
    uint64_t sessionId = 0, practicePresetRevision = 0;
    Activity activity = Activity::Idle;
    Page page = Page::Home;
    bool visible = true;
    bool paused = false;
    bool draftDirty = false;
    bool fileOpen = false;
    bool discardPrompt = false;
    bool aborted = false;
    bool hasResult = false;
    bool voteSubmitted = false;
    std::optional<Preset> pendingPreset;
};

enum class Effect { None, ApplyConfig, ReviewScore, Start, Stop, Pause, Resume, Vote, File, Save, Exit, ToggleCameraGuide };
struct Transition {
    SessionState state;
    Effect effect = Effect::None;
    std::string_view reason;
    bool accepted = true;
};

Transition Reduce(const SessionState&, const LabCommand&);
SubjectView MakeSubjectView(const SessionState&);

} // namespace vrr::app
