#include "ConsoleWidgets.hpp"

namespace vrr::ui::detail {

void Section(const char* label) {
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text, kAccent);
    ImGui::SeparatorText(label);
    ImGui::PopStyleColor();
}

bool BeginCard(const char* id, const char* title, float scale) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {10.0f * scale, 8.0f * scale});
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 7.0f * scale);
    const bool open = ImGui::BeginChild(id, {0.0f, 0.0f}, ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (open && *title) {
        ImGui::TextColored(kAccent, "%s", title);
        ImGui::Dummy({0.0f, 1.0f * scale});
    }
    return open;
}

void EndCard() {
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::Spacing();
}

bool AccentButton(const char* label, const ImVec2& size) {
    ImGui::PushStyleColor(ImGuiCol_Button, {0.15f, 0.38f, 0.50f, 1.0f});
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, {0.19f, 0.48f, 0.62f, 1.0f});
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, {0.14f, 0.33f, 0.45f, 1.0f});
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopStyleColor(3);
    return pressed;
}

void Notice(const char* text, const ImVec4& color) {
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

void Status(const std::string& text) {
    if (!text.empty()) Notice(text.c_str());
}

void Field(const char* label) {
    ImGui::TextWrapped("%s", label);
    ImGui::SetNextItemWidth(-FLT_MIN);
}

bool IntegerField(const char* id, const char* label, int& value, int lo, int hi) {
    return CommitNumber(id, label, value, lo, hi, "%d");
}

bool NumberField(const char* id, const char* label, double& value, double lo, double hi,
                 const char* format) {
    return CommitNumber(id, label, value, lo, hi, format);
}

void DoubleSlider(const char* id, const char* label, double& value, double lo, double hi, const char* format) {
    Field(label);
    ImGui::SliderScalar(id, ImGuiDataType_Double, &value, &lo, &hi, format, kNoInput);
}

// Returns live slider changes or, for deferred settings, changes on release or text commit.
bool SliderWithInput(const char* sliderId, const char* inputId, const char* label,
                     double& value, double lo, double hi, const char* sliderFormat, const char* inputFormat,
                     bool commitOnRelease, bool* sliderActive) {
    Field(label);
    const float avail = ImGui::GetContentRegionAvail().x;
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    const float font = ImGui::GetFontSize();
    const float inputW = std::clamp(avail * 0.30f, 4.6f * font, 6.8f * font);
    const float sliderW = std::max(avail - inputW - gap, 4.0f * font);
    value = std::clamp(std::isfinite(value) ? value : lo, lo, hi);
    const double previous = value;
    ImGui::SetNextItemWidth(sliderW);
    const bool sliderChanged = ImGui::SliderScalar(sliderId, ImGuiDataType_Double, &value, &lo, &hi,
                                                  sliderFormat, ImGuiSliderFlags_AlwaysClamp);
    if (sliderActive) *sliderActive = ImGui::IsItemActive();
    const bool sliderCommitted = ImGui::IsItemDeactivatedAfterEdit() && !ImGui::IsKeyPressed(ImGuiKey_Escape);
    if (!std::isfinite(value)) value = previous;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-FLT_MIN);
    const bool inputCommitted = CommitNumberInline(inputId, value, lo, hi, inputFormat);
    return commitOnRelease ? (sliderCommitted || inputCommitted) : (sliderChanged || inputCommitted);
}

void Metric(const char* label, const std::optional<double>& value, const char* units,
            double multiplier) {
    if (value && std::isfinite(*value)) {
        ImGui::TextWrapped("%s  %.3f %s", label, *value * multiplier, units);
    } else {
        ImGui::TextDisabled("%s  待采集", label);
    }
}

} // namespace vrr::ui::detail
