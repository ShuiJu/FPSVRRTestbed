#include "vrr/app/SessionController.hpp"

#include "vrr/core/BlindTestController.hpp"

#include <windows.h>
#include <dxgi.h>

#include <cmath>
#include <type_traits>

namespace vrr::app {

core::MissingReason BlindPresentMissingReason(int32_t hr) {
    if (FAILED(hr)) return core::MissingReason::DeviceError;
    if (hr == DXGI_STATUS_OCCLUDED) return core::MissingReason::FocusLost;
    return core::MissingReason::None;
}

Priority CommandPriority(const LabCommand& command) {
    return std::visit([](const auto& c) {
        using C = std::decay_t<decltype(c)>;
        if constexpr (std::is_same_v<C, CloseRequested> || std::is_same_v<C, CancelSession> ||
                      std::is_same_v<C, KeepDraft> || std::is_same_v<C, DiscardDraft>) return Priority::Safety;
        else if constexpr (std::is_same_v<C, FocusLost>) return Priority::Focus;
        else if constexpr (std::is_same_v<C, CastVote>) return Priority::Answer;
        else if constexpr (std::is_same_v<C, StartSession> || std::is_same_v<C, ResumeSession>) return Priority::Start;
        else return Priority::Edit;
    }, command);
}

Transition Reduce(const SessionState& before, const LabCommand& command) {
    Transition t{before, Effect::None, {}, true};
    auto& s = t.state;
    const bool idle = s.activity == Activity::Idle;
    const bool available = idle && !s.fileOpen && !s.discardPrompt;
    const auto reject = [&](std::string_view reason) { t.accepted = false; t.reason = reason; };
    const auto stop = [&] {
        s.subject = {};
        s.activity = Activity::Idle;
        s.paused = s.voteSubmitted = false;
        s.visible = true;
        s.page = Page::Home;
        s.aborted = true;
        s.hasResult = false;
        t.effect = Effect::Stop;
    };
    std::visit([&](const auto& c) {
        using C = std::decay_t<decltype(c)>;
        if constexpr (std::is_same_v<C, CloseRequested>) {
            if (!idle) stop();
            // Once Stop has flushed any recording, the adapter rechecks the actual draft state.
            if (s.draftDirty) {
                s.discardPrompt = true;
                s.visible = true;
            } else if (idle) t.effect = Effect::Exit;
        } else if constexpr (std::is_same_v<C, KeepDraft> || std::is_same_v<C, DiscardDraft>) {
            if (!s.discardPrompt) return reject("退出确认已关闭。");
            s.discardPrompt = false;
            if constexpr (std::is_same_v<C, DiscardDraft>) {
                s.draftDirty = false;
                t.effect = Effect::Exit;
            }
        } else if constexpr (std::is_same_v<C, CancelSession>) {
            if (s.discardPrompt) s.discardPrompt = false;
            else if (!idle) stop();
            else reject("当前处于空闲状态。");
        } else if constexpr (std::is_same_v<C, FocusLost>) {
            if (s.activity == Activity::Practice) {
                s.paused = true;
                s.visible = true;
                s.page = Page::Practice;
                t.effect = Effect::Pause;
            } else if (s.activity == Activity::Formal || s.activity == Activity::Benchmark) {
                stop();
                s.subject.phase = PublicPhase::Invalid;
            } else if (s.activity == Activity::Recording || s.activity == Activity::GrayField) stop();
        } else if constexpr (std::is_same_v<C, ResumeSession>) {
            if (!s.paused || s.activity != Activity::Practice) return reject("请先开始一轮练习。");
            s.paused = s.visible = false;
            t.effect = Effect::Resume;
        } else if constexpr (std::is_same_v<C, StartSession>) {
            if (!available || s.pendingPreset || s.subject.phase == PublicPhase::Invalid || c.activity == Activity::Idle)
                return reject("请先结束当前操作或确认预设。");
            if (c.activity == Activity::GrayField && (c.grayStep < 1 || c.grayStep > 3)) return reject("请选择 1 至 3 号灰阶档位。");
            if (c.activity == Activity::Recording && s.draftDirty)
                return reject("请先保存当前乐谱草稿，再开始新录制。");
            s.activity = c.activity;
            ++s.sessionId;
            s.plan = {s.plan.version + 1, c.activity, s.config};
            if (c.practiceMode) s.plan.config.practiceMode = *c.practiceMode;
            s.subject = {};
            if (c.activity == Activity::Formal) s.subject.phase = PublicPhase::Mask;
            s.aborted = s.hasResult = s.voteSubmitted = false;
            if (c.activity != Activity::Capture) s.visible = false;
            t.effect = Effect::Start;
        } else if constexpr (std::is_same_v<C, ObservePhase>) {
            if (s.activity != Activity::Formal || c.sessionId != s.sessionId) return reject({});
            if (c.subject.phase != PublicPhase::AwaitResponse || c.subject.ordinal != s.subject.ordinal)
                s.voteSubmitted = false;
            s.subject = c.subject;
        } else if constexpr (std::is_same_v<C, CastVote>) {
            if (s.activity != Activity::Formal || s.subject.phase != PublicPhase::AwaitResponse || s.voteSubmitted)
                return reject("本轮作答已提交，正在进入下一环节。");
            if (c.choice < 0 || c.choice > 1 || c.ratingA < 0 || c.ratingA > 7 || c.ratingB < 0 || c.ratingB > 7)
                return reject("请先在选项中做出选择。");
            s.voteSubmitted = true;
            t.effect = Effect::Vote;
        } else if constexpr (std::is_same_v<C, SessionFinished>) {
            if (idle || s.sessionId != c.sessionId) return reject({});
            s.hasResult = c.success;
            s.aborted = !c.success;
            s.activity = Activity::Idle;
            s.subject = {};
            s.paused = s.voteSubmitted = false;
        } else if constexpr (std::is_same_v<C, DraftChanged>) {
            s.draftDirty = c.dirty;
        } else if constexpr (std::is_same_v<C, ToggleConsole>) {
            if (s.fileOpen || s.discardPrompt || s.activity == Activity::Formal || s.activity == Activity::Recording ||
                s.activity == Activity::Benchmark || s.activity == Activity::Playback || s.paused ||
                s.subject.phase == PublicPhase::Invalid)
                return reject("当前测试期间工作台保持锁定。");
            s.visible = !s.visible;
        } else if constexpr (std::is_same_v<C, ToggleCameraGuide>) {
            if (s.fileOpen || s.discardPrompt || s.activity == Activity::Formal || s.activity == Activity::GrayField ||
                s.subject.phase == PublicPhase::Invalid)
                return reject("当前测试期间构图校准框保持锁定。");
            t.effect = Effect::ToggleCameraGuide;
        } else if constexpr (std::is_same_v<C, Navigate>) {
            if (!available) return reject("当前任务进行中，结束后可切换页面。");
            s.visible = true;
            s.page = c.page;
            s.subject = {};
        } else if constexpr (std::is_same_v<C, ChooseFile>) {
            if (!available) return reject("请在任务结束后打开文件对话框。");
            s.fileOpen = true;
            t.effect = Effect::File;
        } else if constexpr (std::is_same_v<C, FileClosed>) {
            s.fileOpen = false;
        } else if constexpr (std::is_same_v<C, SaveReport>) {
            if (!available) return reject("请在任务结束后保存报告。");
            t.effect = Effect::Save;
        } else if constexpr (std::is_same_v<C, EditSetting>) {
            if (!available) return reject("当前任务进行中，参数已锁定。");
            s.config = c.config;
        } else if constexpr (std::is_same_v<C, ApplyPreset>) {
            if (!available) return reject("请在任务结束后应用预设。");
            if (c.preset == Preset::ScoreCompare) {
                // Comparing a score projects a result; it is not a configuration edit.
                t.effect = Effect::ReviewScore;
                return;
            }
            if (c.preset == Preset::Cadence300 && std::abs(s.config.outputHz - 540.0) > 1.0 && !c.confirmed) {
                s.pendingPreset = c.preset;
                t.reason = "当前显示器刷新率与 540 Hz 有差异，确认后将按实际刷新率应用预设。";
                return;
            }
            if (c.preset == Preset::DarkSweep && !c.confirmed) {
                s.pendingPreset = c.preset;
                t.reason = "请确认光电传感器已就绪，再应用暗场测试光照。";
                return;
            }
            s.pendingPreset.reset();
            s.previousPreset = SessionState::PresetSnapshot{s.config, s.page};
            if (c.preset == Preset::Cadence300) {
                s.config.targetFps = 300;
                s.config.controlFps = s.config.outputHz > 0 ? s.config.outputHz / 2 : 0;
                s.config.perfect = s.config.human = s.config.requestVrr = true;
            } else if (c.preset == Preset::Queue35) s.config.gpuMs = 3.5;
            for (const auto& entry : kPracticePresets) if (c.preset == entry.id) {
                s.config.practiceMode = entry.mode;
                ++s.practicePresetRevision;
                s.page = Page::Practice;
            }
            t.effect = Effect::ApplyConfig;
        } else if constexpr (std::is_same_v<C, UndoPreset>) {
            if (!available) return reject("请在任务结束后撤销预设。");
            if (s.pendingPreset) { s.pendingPreset.reset(); return; }
            if (!s.previousPreset) return reject("当前已是初始预设状态。");
            if (s.config.practiceMode != s.previousPreset->config.practiceMode) ++s.practicePresetRevision;
            s.config = s.previousPreset->config;
            s.page = s.previousPreset->page;
            s.previousPreset.reset();
            t.effect = Effect::ApplyConfig;
        }
    }, command);
    return t;
}

SubjectView MakeSubjectView(const SessionState& state) {
    if (state.activity == Activity::Formal || state.subject.phase == PublicPhase::Invalid) return state.subject;
    return {};
}

} // namespace vrr::app
