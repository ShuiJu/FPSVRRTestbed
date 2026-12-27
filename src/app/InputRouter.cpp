#include "vrr/app/InputRouter.hpp"

namespace vrr::app {

RouteResult RouteKey(const KeyEdge& key, const InputContext& ctx) {
    RouteResult r{ctx.routing, {}, KeyAction::None, Priority::Edit};
    if (key.seq <= r.routing.lastSeq) return r;
    r.routing.lastSeq = key.seq;
    const auto send = [&](LabCommand cmd) { r.priority = CommandPriority(cmd); r.command = cmd; };
    if (key.kind == EdgeKind::Close) { send(CloseRequested{}); return r; }
    if (key.kind == EdgeKind::FocusLost) {
        r.routing.held.fill(false);
        send(FocusLost{});
        return r;
    }
    if (key.key == Key::Other || key.key == Key::Count) { r.action = KeyAction::Pass; return r; }
    auto& held = r.routing.held[static_cast<std::size_t>(key.key)];
    if (key.kind == EdgeKind::Up) { held = false; r.action = KeyAction::Pass; return r; }
    const bool repeated = held || key.repeat;
    held = true;
    if (repeated) {
        if (key.key != Key::Escape && (ctx.editing || ctx.popup || ctx.navigation)) r.action = KeyAction::Pass;
        return r;
    }
    if (key.key == Key::Escape) {
        r.priority = Priority::Safety;
        if (ctx.fileDialog) r.action = KeyAction::DismissFile;
        else if (ctx.discardPrompt) send(KeepDraft{});
        else if (ctx.activity != Activity::Idle || (ctx.phase != PublicPhase::Idle && ctx.phase != PublicPhase::Invalid))
            send(CancelSession{});
        else if (ctx.phase == PublicPhase::Invalid) { send(Navigate{Page::Home}); r.priority = Priority::Safety; }
        else if (ctx.popup) r.action = KeyAction::DismissPopup;
        else if (ctx.editing) r.action = KeyAction::DismissEditor;
        else { send(ToggleConsole{}); r.priority = Priority::Safety; }
        return r;
    }
    if (ctx.fileDialog || ctx.discardPrompt) return r;
    if (ctx.activity == Activity::Formal || ctx.activity == Activity::Benchmark) return r;
    if (ctx.activity != Activity::Idle) {
        if (ctx.activity == Activity::Playback && key.key == Key::K) send(CancelSession{});
        return r;
    }
    if (ctx.editing || ctx.popup || (ctx.navigation && key.key == Key::Tab)) {
        r.action = KeyAction::Pass;
        return r;
    }
    if (key.ctrl) {
        if (key.key == Key::O) send(ChooseFile{FileMode::OpenScore});
        else if (key.key == Key::S) send(ChooseFile{FileMode::SaveScore});
        else r.action = KeyAction::Pass;
    } else if (key.alt) r.action = KeyAction::Pass;
    else switch (key.key) {
    case Key::F1: case Key::Tab: send(ToggleConsole{}); break;
    case Key::L: r.action = KeyAction::ToggleLock; break;
    case Key::K: r.action = KeyAction::Flick; r.priority = Priority::Start; break;
    case Key::Space: r.action = KeyAction::Play; r.priority = Priority::Start; break;
    case Key::F: r.action = KeyAction::Flash; break;
    case Key::Bright: r.action = KeyAction::Bright; break;
    case Key::Dark: r.action = KeyAction::Dark; break;
    case Key::G: r.action = KeyAction::ToggleCameraGuide; break;
    default: r.action = KeyAction::Pass; break;
    }
    return r;
}

Page RouteScreenshotTab(std::optional<Page> legacyPage) { return legacyPage.value_or(Page::Home); }

} // namespace vrr::app
