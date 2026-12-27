#include "TestHarness.hpp"
#include "vrr/app/InputRouter.hpp"
#include "vrr/app/SessionController.hpp"

using namespace vrr::app;

VRR_TEST(input_router, EscapeMatrix) {
    constexpr PublicPhase phases[] = {PublicPhase::Idle, PublicPhase::Mask, PublicPhase::Countdown,
        PublicPhase::Play, PublicPhase::AwaitResponse, PublicPhase::Invalid};
    constexpr Activity activities[] = {Activity::Idle, Activity::Practice, Activity::Benchmark, Activity::Capture,
        Activity::Recording, Activity::Playback, Activity::Formal};
    for (auto phase : phases) for (auto activity : activities)
    for (bool file : {false,true}) for (bool discard : {false,true})
    for (bool editor : {false,true}) for (bool popup : {false,true}) {
        InputContext ctx{{}, activity, phase, file, discard, editor, popup, false};
        const auto first = RouteKey({1, Key::Escape, EdgeKind::Down}, ctx);
        VRR_CHECK(first.priority == Priority::Safety);
        if (file) VRR_CHECK(first.action == KeyAction::DismissFile && !first.command);
        else if (discard) VRR_CHECK(first.command && std::holds_alternative<KeepDraft>(*first.command));
        else if (activity != Activity::Idle || (phase != PublicPhase::Idle && phase != PublicPhase::Invalid)) {
            VRR_CHECK(first.command && std::holds_alternative<CancelSession>(*first.command));
        } else if (phase == PublicPhase::Invalid) {
            const auto* navigate = first.command ? std::get_if<Navigate>(&*first.command) : nullptr;
            VRR_CHECK(navigate && navigate->page == Page::Home);
        } else if (popup || editor) {
            VRR_CHECK(!first.command && first.action == (popup ? KeyAction::DismissPopup : KeyAction::DismissEditor));
        } else VRR_CHECK(first.command && std::holds_alternative<ToggleConsole>(*first.command));
        ctx.routing = first.routing;
        const auto duplicate = RouteKey({1, Key::Escape, EdgeKind::Down}, ctx);
        const auto repeat = RouteKey({2, Key::Escape, EdgeKind::Down, true}, ctx);
        const auto held = RouteKey({3, Key::Escape, EdgeKind::Down}, ctx);
        VRR_CHECK(!duplicate.command && !repeat.command && !held.command && duplicate.action == KeyAction::None &&
            repeat.action == KeyAction::None && held.action == KeyAction::None);
        ctx.routing = RouteKey({4, Key::Escape, EdgeKind::Up}, ctx).routing;
        const auto again = RouteKey({5, Key::Escape, EdgeKind::Down}, ctx);
        VRR_CHECK(again.action == first.action && again.command.has_value() == first.command.has_value());
        const auto blur = RouteKey({6, Key::Other, EdgeKind::FocusLost}, {again.routing, activity, phase});
        VRR_CHECK(blur.priority == Priority::Focus && blur.command && std::holds_alternative<FocusLost>(*blur.command));
        for (const bool down : blur.routing.held) VRR_CHECK(!down);
        const auto close = RouteKey({7, Key::Other, EdgeKind::Close}, {blur.routing, activity, phase});
        VRR_CHECK(close.priority == Priority::Safety && close.command && std::holds_alternative<CloseRequested>(*close.command));
    }
}

VRR_TEST(input_router, HotkeysRespectFocusAndActivity) {
    InputContext ctx;
    ctx.editing = true;
    for (auto key : {Key::Tab, Key::L, Key::K, Key::Space, Key::F, Key::Bright, Key::Dark, Key::S}) {
        const auto r = RouteKey({1,key,EdgeKind::Down},ctx);
        VRR_CHECK(r.action == KeyAction::Pass && !r.command);
    }
    ctx.editing = false;
    ctx.navigation = true;
    VRR_CHECK(RouteKey({1,Key::Tab,EdgeKind::Down},ctx).action == KeyAction::Pass);
    ctx.activity = Activity::Formal;
    for (auto key : {Key::F1, Key::L, Key::K, Key::Space, Key::F, Key::Bright, Key::Dark, Key::S}) {
        const auto r = RouteKey({1,key,EdgeKind::Down,false,true},ctx);
        VRR_CHECK(r.action == KeyAction::None && !r.command);
    }
    ctx.phase = PublicPhase::AwaitResponse;
    VRR_CHECK(RouteKey({1,Key::Space,EdgeKind::Down},ctx).action == KeyAction::None);
    ctx.activity = Activity::Recording;
    VRR_CHECK(!RouteKey({1,Key::F1,EdgeKind::Down},ctx).command);
    VRR_CHECK(!RouteKey({1,Key::S,EdgeKind::Down,false,true},ctx).command);
    ctx = {};
    const auto save = RouteKey({1,Key::S,EdgeKind::Down,false,true},ctx);
    VRR_CHECK(save.command && std::get<ChooseFile>(*save.command).mode == FileMode::SaveScore);
    VRR_CHECK(RouteScreenshotTab({}) == Page::Home && RouteScreenshotTab(Page::Blind) == Page::Blind);
}

VRR_TEST(input_router, CameraGuideHotkeyRespectsFocusAndActivity) {
    InputContext ctx;
    const auto idle = RouteKey({1, Key::G, EdgeKind::Down}, ctx);
    VRR_CHECK(idle.action == KeyAction::ToggleCameraGuide && !idle.command);
    ctx.editing = true;
    const auto editing = RouteKey({2, Key::G, EdgeKind::Down}, ctx);
    VRR_CHECK(editing.action == KeyAction::Pass && !editing.command);
    ctx.editing = false;
    ctx.activity = Activity::Formal;
    const auto formal = RouteKey({3, Key::G, EdgeKind::Down}, ctx);
    VRR_CHECK(formal.action == KeyAction::None && !formal.command);
}

VRR_TEST(input_router, EscapeAcknowledgesInvalidationWithoutHidingWorkbench) {
    const auto formal = Reduce({}, StartSession{Activity::Formal}).state;
    const auto invalid = Reduce(formal, FocusLost{}).state;
    InputContext ctx;
    ctx.phase = invalid.subject.phase;
    const auto esc = RouteKey({1, Key::Escape, EdgeKind::Down}, ctx);
    VRR_CHECK(esc.priority == Priority::Safety && esc.command);
    if (!esc.command) return;
    const auto restored = Reduce(invalid, *esc.command);
    VRR_CHECK(restored.accepted && restored.state.visible && restored.state.page == Page::Home &&
        MakeSubjectView(restored.state).phase == PublicPhase::Idle);
    ctx.routing = esc.routing;
    ctx.phase = restored.state.subject.phase;
    const auto held = RouteKey({2, Key::Escape, EdgeKind::Down, true}, ctx);
    VRR_CHECK(!held.command && held.action == KeyAction::None);
}
