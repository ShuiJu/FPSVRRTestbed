#include "ConsolePanels.hpp"
#include "ConsoleWidgets.hpp"

namespace vrr::ui::detail {

namespace {

void Rating(const char* id, const char* label, int& value) {
    const char* const names[] = {"跳过评分", "1", "2", "3", "4", "5", "6", "7"};
    value = std::clamp(value, 0, 7);
    Field(label);
    ImGui::Combo(id, &value, names, IM_ARRAYSIZE(names));
}

} // namespace

void VoteModal(Ballot s, ConsoleActions& actions, ImVec2 display, bool newRound) {
    constexpr const char* title = "盲测作答##vrrVote";
    ImGui::Begin("##vrrVoteHost", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground |
        ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoBringToFrontOnFocus);
    if (newRound) {
        s.choice = -1;
        s.ratingA = s.ratingB = 0;
        ImGui::OpenPopup(title);
    }
    ImGui::SetNextWindowPos({display.x * 0.5f, display.y * 0.5f}, ImGuiCond_Always, {0.5f, 0.5f});
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize({std::min(27.5f * em, display.x - 12.0f), 0.0f}, ImGuiCond_Always);
    ImGui::SetNextWindowSizeConstraints({0, 0}, {display.x - 12.0f, display.y - 12.0f});
    ImGui::SetNextWindowBgAlpha(0.97f);
    if (ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove |
                               ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings)) {
        const bool abx = s.protocol == core::BlindProtocol::ABX;
        ImGui::TextColored(kAccent, "题目 %d", s.ordinal);
        if (s.session) ImGui::TextColored(kSubtle, "S-%llu", static_cast<unsigned long long>(s.session));
        {
            ButtonRow choices(7.0f);
            if (choices.Button(abx ? "X 与 A 相同" : "A 更流畅", s.choice == 0)) s.choice = 0;
            if (choices.Button(abx ? "X 与 B 相同" : "B 更流畅", s.choice == 1)) s.choice = 1;
        }
        Section("流畅度评分（1~7 分，选填）");
        Rating("##ratingA", "A 段评分", s.ratingA);
        Rating("##ratingB", "B 段评分", s.ratingB);
        ImGui::Spacing();
        ButtonRow controls(7.0f);
        ImGui::BeginDisabled(s.choice != 0 && s.choice != 1);
        actions.voteBlind = controls.Button("提交作答");
        ImGui::EndDisabled();
        actions.abortBlind = controls.Button("结束测试");
        if (actions.voteBlind || actions.abortBlind) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::End();
}

} // namespace vrr::ui::detail
