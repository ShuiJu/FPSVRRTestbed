#pragma once

#include "vrr/app/LabContracts.hpp"
#include <array>
#include <cstddef>
#include <optional>

namespace vrr::app {

enum class Key { Other, Escape, F1, Tab, L, K, Space, F, Bright, Dark, O, S, G, Count };
enum class EdgeKind { Down, Up, FocusLost, Close };
struct KeyEdge {
    uint64_t seq;
    Key key;
    EdgeKind kind;
    bool repeat = false;
    bool ctrl = false;
    bool alt = false;
};
struct RoutingState {
    uint64_t lastSeq = 0;
    std::array<bool, static_cast<std::size_t>(Key::Count)> held{};
};
struct InputContext {
    RoutingState routing;
    Activity activity = Activity::Idle;
    PublicPhase phase = PublicPhase::Idle;
    bool fileDialog = false;
    bool discardPrompt = false;
    bool editing = false;
    bool popup = false;
    bool navigation = false;
};
enum class KeyAction { None, Pass, DismissEditor, DismissPopup, DismissFile, ToggleLock, Flick, Play, Flash, Bright, Dark, ToggleCameraGuide };
struct RouteResult {
    RoutingState routing;
    std::optional<LabCommand> command;
    KeyAction action = KeyAction::None;
    Priority priority = Priority::Edit;
};

RouteResult RouteKey(const KeyEdge&, const InputContext&);
Page RouteScreenshotTab(std::optional<Page> legacyPage);

} // namespace vrr::app
