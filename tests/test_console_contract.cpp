#include "../src/ui/ConsolePanels.hpp"

#include <array>
#include <iterator>
#include <string_view>
#include <type_traits>

namespace {
using namespace vrr::ui;

static_assert(std::is_aggregate_v<ConsoleState> && std::is_aggregate_v<ConsoleActions>);
static_assert(static_cast<int>(ConsoleUiMode::Normal) == 0 && static_cast<int>(ConsoleUiMode::VoteOnly) == 1 &&
              static_cast<int>(ConsoleUiMode::BlindHudOnly) == 2);
static_assert(static_cast<int>(UiCameraMode::FreeAim) == 0 && static_cast<int>(UiCameraMode::TargetLock) == 1 &&
              static_cast<int>(UiCameraMode::SingleFlick) == 2 && static_cast<int>(UiCameraMode::ScorePlayback) == 3);
using BuildMode = ConsoleActions (DebugConsoleUI::*)(ConsoleState&, ConsoleUiMode);
using BuildVote = ConsoleActions (DebugConsoleUI::*)(ConsoleState&, bool);
static_assert(std::is_same_v<decltype(static_cast<BuildMode>(&DebugConsoleUI::Build)), BuildMode>);
static_assert(std::is_same_v<decltype(static_cast<BuildVote>(&DebugConsoleUI::Build)), BuildVote>);
static_assert(std::is_same_v<decltype(&DebugConsoleUI::Render), void (DebugConsoleUI::*)(vrr::render::Dx12Context&)>);
static_assert(std::is_same_v<decltype(&DebugConsoleUI::ActiveTab), ConsoleTab (DebugConsoleUI::*)() const>);
static_assert(std::is_same_v<decltype(&DebugConsoleUI::SelectTab), void (DebugConsoleUI::*)(ConsoleTab)>);

constexpr std::array tabs{ConsoleTab::Waveform, ConsoleTab::Latency, ConsoleTab::Scene, ConsoleTab::Score, ConsoleTab::Blind};
constexpr std::array<std::string_view, tabs.size()> tabIds{"##waveform", "##latency", "##scene", "##score", "##blind"};
static_assert(std::size(detail::kTabs) == tabs.size());
static_assert([] {
    for (size_t i = 0; i < tabs.size(); ++i) {
        if (detail::kTabs[i].id != tabs[i] || static_cast<size_t>(tabs[i]) != i ||
            detail::kTabs[i].scrollId != tabIds[i]) return false;
    }
    return true;
}());

constexpr ConsoleActions actions;
static_assert(!actions.profileChanged && !actions.importCapture && actions.loadBuiltinSample == -1 &&
              !actions.replayModeChanged && !actions.applyFluctuationMode && !actions.clampToCeiling &&
              !actions.generateAr && actions.hitchMs == 0.0 && actions.hitchFrames == 1 && !actions.flash &&
              !actions.capture && !actions.exportCsv && !actions.exportJson && !actions.exportBlindCsv &&
              !actions.exportBlindJson && !actions.selectScore && !actions.playScore && !actions.stopScore &&
              !actions.recordScore && !actions.saveScore && !actions.loadScore && !actions.browseScore &&
              !actions.importLegacyScore && !actions.bindLegacy && !actions.startBlind && !actions.voteBlind &&
              !actions.abortBlind && !actions.triggerFlick && !actions.stopFlick);
} // namespace

int main() { return 0; }
