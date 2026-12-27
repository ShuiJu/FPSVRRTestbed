#pragma once

#include <imgui.h>
#include <algorithm>
#include <cfloat>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <type_traits>

namespace vrr::ui::detail {

inline constexpr ImVec4 kAccent{0.47f, 0.79f, 0.94f, 1.0f};
inline constexpr ImVec4 kSubtle{0.65f, 0.73f, 0.79f, 1.0f};
inline constexpr ImVec4 kWarning{1.0f, 0.74f, 0.43f, 1.0f};
inline constexpr float kPanelAlpha = 0.94f;
inline constexpr const char* kSyncShort[] = {"VRR", "撕裂", "VSync", "Fast"};
inline constexpr const char* kFluctuationLabels[] = {"完美", "Async", "Reflex"};
inline constexpr auto kNoInput = ImGuiSliderFlags_NoInput;
void Section(const char* label);
bool BeginCard(const char* id, const char* title, float scale);
void EndCard();
bool AccentButton(const char* label, const ImVec2& size = {-FLT_MIN, 0.0f});
void Notice(const char* text, const ImVec4& color = kSubtle);
void Status(const std::string& text);
void Field(const char* label);
bool IntegerField(const char* id, const char* label, int& value, int lo, int hi);
bool NumberField(const char* id, const char* label, double& value, double lo, double hi,
                 const char* format = "%.2f");
void DoubleSlider(const char* id, const char* label, double& value, double lo, double hi, const char* format);
bool SliderWithInput(const char* sliderId, const char* inputId, const char* label,
                     double& value, double lo, double hi, const char* sliderFormat, const char* inputFormat,
                     bool commitOnRelease = false, bool* sliderActive = nullptr);
void Metric(const char* label, const std::optional<double>& value, const char* units,
            double multiplier = 1.0);
void ApplyTheme(ImGuiStyle& style);
bool LoadFonts(ImFontAtlas& atlas);

// Fit short actions side by side where there is room; otherwise make each a full row.
struct ButtonRow {
    explicit ButtonRow(float minWidthInEms, int itemCount = 0)
        : width(ImGui::GetContentRegionAvail().x), gap(ImGui::GetStyle().ItemSpacing.x), total(itemCount) {
        const float minWidth = minWidthInEms * ImGui::GetFontSize();
        const int fit = std::clamp(static_cast<int>((width + gap) / (minWidth + gap)), 1, total ? total : 2);
        const int rows = total ? (total + fit - 1) / fit : 1;
        columns = total ? (total + rows - 1) / rows : fit;
    }

    bool Button(const char* label, bool selected = false) {
        const int col = index % columns;
        const int rowSize = total ? std::min(columns, total - (index - col)) : columns;
        ++index;
        if (col != 0) ImGui::SameLine();
        if (selected) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            ImGui::PushStyleColor(ImGuiCol_Text, kAccent);
        }
        const bool pressed = ImGui::Button(label, {(width - (rowSize - 1) * gap) / rowSize, 0});
        if (selected) ImGui::PopStyleColor(2);
        return pressed;
    }

    float width, gap;
    int total, columns;
    int index = 0;
};

// Reset a persisted UI choice on a new app revision, not on equal enum values.
inline void SyncSelection(ImGuiID selection, uint64_t revision, int value) {
    auto& store = *ImGui::GetStateStorage();
    ImGui::PushID(static_cast<int>(selection));
    const auto loKey = ImGui::GetID("revision_lo"), hiKey = ImGui::GetID("revision_hi");
    ImGui::PopID();
    const auto lo = static_cast<int>(static_cast<uint32_t>(revision));
    const auto hi = static_cast<int>(revision >> 32);
    if (store.GetInt(loKey,-1) != lo || store.GetInt(hiKey,-1) != hi) {
        store.SetInt(loKey,lo); store.SetInt(hiKey,hi); store.SetInt(selection,value);
    }
}

template <class Enum, size_t N>
bool EnumButtons(Enum& value, const char* const (&labels)[N], float minWidth, int disabledIndex = -1) {
    ButtonRow row(minWidth, static_cast<int>(N));
    const Enum previous = value;
    for (int i = 0; i < static_cast<int>(N); ++i) {
        const auto choice = static_cast<Enum>(i);
        ImGui::BeginDisabled(i == disabledIndex);
        if (row.Button(labels[i], choice == previous)) value = choice;
        ImGui::EndDisabled();
    }
    return value != previous;
}

template <class Enum, size_t N>
bool EnumCombo(const char* id, const char* label, Enum& value, const char* const (&names)[N]) {
    Field(label);
    int index = static_cast<int>(value);
    if (!ImGui::Combo(id, &index, names, static_cast<int>(N))) return false;
    value = static_cast<Enum>(index);
    return true;
}

template <class T>
bool CommitNumberInline(const char* id, T& value, T lo, T hi, const char* format) {
    char text[64];
    std::snprintf(text, sizeof(text), format, value);
    constexpr auto numberChars = std::is_floating_point_v<T> ? ImGuiInputTextFlags_CharsScientific
                                                            : ImGuiInputTextFlags_CharsDecimal;
    // InputText keeps the draft between frames and hands it back on blur or Enter.
    const bool entered = ImGui::InputText(id, text, sizeof(text), numberChars | ImGuiInputTextFlags_EnterReturnsTrue |
                                         ImGuiInputTextFlags_AutoSelectAll);
    if (!entered && (!ImGui::IsItemDeactivatedAfterEdit() || ImGui::IsKeyPressed(ImGuiKey_Escape))) return false;
    const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    const char* begin = text;
    const char* end = text + std::char_traits<char>::length(text);
    while (begin != end && space(*begin)) ++begin;
    while (begin != end && space(end[-1])) --end;
    if (begin != end && *begin == '+') ++begin;
    T next{};
    const auto parsed = std::from_chars(begin, end, next);
    if (parsed.ec != std::errc{} || parsed.ptr != end || lo > hi) return false;
    if constexpr (std::is_floating_point_v<T>) {
        if (!std::isfinite(next)) return false;
    }
    next = std::clamp(next, lo, hi);
    if (value == next) return false;
    value = next;
    return true;
}

template <class T>
bool CommitNumber(const char* id, const char* label, T& value, T lo, T hi, const char* format) {
    Field(label);
    return CommitNumberInline(id, value, lo, hi, format);
}

template <class T>
void PlotMs(const char* id, std::span<const T> samples, float height, int offset = 0,
            const char* empty = "等待测量样本") {
    struct Bounds {
        double lo = std::numeric_limits<double>::infinity();
        double hi = -std::numeric_limits<double>::infinity();
        int valid = 0;
    } b;
    for (const T sample : samples) {
        const double ms = static_cast<double>(sample);
        if (!std::isfinite(ms) || ms <= 0.0 || ms > FLT_MAX) continue;
        b.lo = std::min(b.lo, ms);
        b.hi = std::max(b.hi, ms);
        ++b.valid;
    }
    if (b.valid == 0) {
        Notice(empty);
        return;
    }
    ImGui::PushStyleColor(ImGuiCol_Text, kSubtle);
    ImGui::TextWrapped("%d 帧   最小 %.3f ms   最大 %.3f ms", b.valid, b.lo, b.hi);
    ImGui::PopStyleColor();
    if (static_cast<size_t>(b.valid) != samples.size()) {
        Notice("采样数据刷新中，完整帧到齐后绘制折线。");
        return;
    }
    const int count = b.valid;
    const double pad = std::max((b.hi - b.lo) * 0.08, 0.005);
    ImGui::PlotLines(id, [](void* data, int index) -> float {
        return static_cast<float>((*static_cast<const std::span<const T>*>(data))[static_cast<size_t>(index)]);
    }, &samples, count, std::clamp(offset, 0, count - 1), nullptr,
        static_cast<float>(std::max(0.0, b.lo - pad)),
        static_cast<float>(std::min(static_cast<double>(FLT_MAX), b.hi + pad)),
        {ImGui::GetContentRegionAvail().x, height});
}

} // namespace vrr::ui::detail
