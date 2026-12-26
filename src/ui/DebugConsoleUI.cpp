#include "vrr/ui/DebugConsoleUI.hpp"
#include "vrr/core/BuiltinCaptureSamples.hpp"

#include <imgui.h>
#include <imgui_impl_dx12.h>
#include <imgui_impl_win32.h>

#include <algorithm>
#include <bit>
#include <cassert>
#include <cfloat>
#include <charconv>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <type_traits>
#include <vector>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace vrr::ui {
namespace {

constexpr ImVec4 kAccent{0.47f, 0.79f, 0.94f, 1.0f};
constexpr ImVec4 kSubtle{0.65f, 0.73f, 0.79f, 1.0f};
constexpr ImVec4 kWarning{1.0f, 0.74f, 0.43f, 1.0f};
constexpr float kPanelAlpha = 0.94f;
constexpr const char* kSyncLabels[] = {
    "VRR + VSync", "固定刷新 / 允许撕裂", "固定刷新 + VSync", "固定刷新 / Fast Sync（模拟）",
};
constexpr const char* kStabilityLabels[] = {"理想恒定", "紧凑抖动", "宽尾抖动", "自定义"};
constexpr const char* kSyncShort[] = {"VRR", "撕裂", "VSync", "Fast"};
constexpr const char* kLowLatencyLabels[] = {"关", "开", "Boost"};
constexpr const char* kFluctuationLabels[] = {"完美", "Async", "Reflex"};
constexpr const char* kCameraLabels[] = {"自由视角", "锁移动靶 (L)", "一次定位 (K)", "乐谱回放"};
constexpr UINT kDescriptorCount = 64;
constexpr auto kNoInput = ImGuiSliderFlags_NoInput;

struct CurrentContext {
    explicit CurrentContext(ImGuiContext* context) : previous(ImGui::GetCurrentContext()) {
        ImGui::SetCurrentContext(context);
    }
    ~CurrentContext() { ImGui::SetCurrentContext(previous); }
    ImGuiContext* previous;
};

struct TabInfo {
    ConsoleTab id;
    const char* label;
    const char* title;
    const char* scrollId;
};

constexpr TabInfo kTabs[] = {
    {ConsoleTab::Waveform, "控制台", "日常测试控制台", "##waveform"},
    {ConsoleTab::Latency, "延迟", "同步与低延迟", "##latency"},
    {ConsoleTab::Scene, "测量", "光电测量与负载", "##scene"},
    {ConsoleTab::Score, "乐谱", "轨迹乐谱与录制", "##score"},
    {ConsoleTab::Blind, "盲测", "双盲对比测试", "##blind"},
};

void ApplyTheme(ImGuiStyle& style) {
    ImGui::StyleColorsDark(&style);
    style.WindowPadding = {14, 12};
    style.FramePadding = {8, 5};
    style.ItemSpacing = {8, 7};
    style.ItemInnerSpacing = {6, 5};
    style.WindowRounding = 9;
    style.ChildRounding = 6;
    style.FrameRounding = 5;
    style.PopupRounding = 7;
    style.ScrollbarSize = 11;
    style.SeparatorTextPadding = {0, 5};
    auto& c = style.Colors;
    c[ImGuiCol_Text] = {0.92f, 0.95f, 0.97f, 1};
    c[ImGuiCol_TextDisabled] = kSubtle;
    c[ImGuiCol_WindowBg] = {0.045f, 0.065f, 0.088f, kPanelAlpha};
    c[ImGuiCol_ChildBg] = {0.07f, 0.10f, 0.135f, 0.92f};
    c[ImGuiCol_PopupBg] = {0.06f, 0.09f, 0.12f, 0.98f};
    c[ImGuiCol_ModalWindowDimBg] = {0.02f, 0.03f, 0.04f, 0.36f};
    c[ImGuiCol_Border] = c[ImGuiCol_Separator] = {0.31f, 0.42f, 0.51f, 0.53f};
    c[ImGuiCol_FrameBg] = {0.12f, 0.17f, 0.22f, 0.96f};
    c[ImGuiCol_FrameBgHovered] = {0.17f, 0.25f, 0.32f, 1};
    c[ImGuiCol_FrameBgActive] = {0.20f, 0.30f, 0.39f, 1};
    c[ImGuiCol_Button] = {0.15f, 0.22f, 0.29f, 1};
    c[ImGuiCol_ButtonHovered] = {0.21f, 0.34f, 0.43f, 1};
    c[ImGuiCol_ButtonActive] = {0.25f, 0.42f, 0.53f, 1};
    c[ImGuiCol_Header] = {0.13f, 0.20f, 0.27f, 1};
    c[ImGuiCol_HeaderHovered] = c[ImGuiCol_ButtonHovered];
    c[ImGuiCol_HeaderActive] = c[ImGuiCol_ButtonActive];
    c[ImGuiCol_CheckMark] = c[ImGuiCol_PlotLines] = kAccent;
    c[ImGuiCol_SliderGrab] = {0.27f, 0.56f, 0.72f, 1.0f};
    c[ImGuiCol_SliderGrabActive] = {0.34f, 0.68f, 0.86f, 1.0f};
    c[ImGuiCol_PlotLinesHovered] = kWarning;
}

bool TryFont(ImFontAtlas& atlas, const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const auto size = static_cast<std::streamoff>(file.tellg());
    if (size <= 0 || size > (std::numeric_limits<int>::max)()) return false;
    void* bytes = ImGui::MemAlloc(static_cast<size_t>(size));
    if (!bytes) return false;
    file.seekg(0);
    if (!file.read(static_cast<char*>(bytes), static_cast<std::streamsize>(size))) {
        ImGui::MemFree(bytes);
        return false;
    }
    ImFontConfig config;
    config.OversampleH = 1;
    config.OversampleV = 1;
    atlas.AddFontFromMemoryTTF(bytes, static_cast<int>(size), 16.0f, &config,
                               atlas.GetGlyphRangesChineseFull());
    if (atlas.Build()) return true;
    atlas.Clear();
    return false;
}

bool LoadFonts(ImFontAtlas& atlas) {
    wchar_t windowsDir[MAX_PATH];
    const UINT length = GetWindowsDirectoryW(windowsDir, MAX_PATH);
    if (length > 0 && length < MAX_PATH) {
        const auto fontDir = std::filesystem::path(windowsDir) / L"Fonts";
        if (TryFont(atlas, fontDir / L"msyh.ttc") || TryFont(atlas, fontDir / L"simhei.ttf")) {
            return true;
        }
    }
    ImFontConfig config;
    config.SizePixels = 16.0f;
    atlas.AddFontDefault(&config);
    return atlas.Build();
}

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

bool AccentButton(const char* label, const ImVec2& size = {-FLT_MIN, 0.0f}) {
    ImGui::PushStyleColor(ImGuiCol_Button, {0.15f, 0.38f, 0.50f, 1.0f});
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, {0.19f, 0.48f, 0.62f, 1.0f});
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, {0.14f, 0.33f, 0.45f, 1.0f});
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopStyleColor(3);
    return pressed;
}

void Notice(const char* text, const ImVec4& color = kSubtle) {
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

void Status(const std::string& text) {
    if (!text.empty()) Notice(text.c_str());
}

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

void Field(const char* label) {
    ImGui::TextWrapped("%s", label);
    ImGui::SetNextItemWidth(-FLT_MIN);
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

bool IntegerField(const char* id, const char* label, int& value, int lo, int hi) {
    return CommitNumber(id, label, value, lo, hi, "%d");
}

bool NumberField(const char* id, const char* label, double& value, double lo, double hi,
                 const char* format = "%.2f") {
    return CommitNumber(id, label, value, lo, hi, format);
}

void DoubleSlider(const char* id, const char* label, double& value, double lo, double hi, const char* format) {
    Field(label);
    ImGui::SliderScalar(id, ImGuiDataType_Double, &value, &lo, &hi, format, kNoInput);
}

// Returns live slider changes or, for deferred settings, changes on release or text commit.
bool SliderWithInput(const char* sliderId, const char* inputId, const char* label,
                     double& value, double lo, double hi, const char* sliderFormat, const char* inputFormat,
                     bool commitOnRelease = false, bool* sliderActive = nullptr) {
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
            double multiplier = 1.0) {
    if (value && std::isfinite(*value)) {
        ImGui::TextWrapped("%s  %.3f %s", label, *value * multiplier, units);
    } else {
        ImGui::TextDisabled("%s  待采集", label);
    }
}

template <class T>
void PlotMs(const char* id, std::span<const T> samples, float height, int offset = 0,
            const char* empty = "暂无测量样本") {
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
        Notice("窗口包含无效样本，不绘制折线。");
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

void ReplaySource(WaveformTabState& s, ConsoleActions& actions) {
    const auto& samples = core::kBuiltinCaptureSamples;
    constexpr const char* labels[] = {"Async 240", "Async 457", "Reflex 457", "NV 240"};
    const auto& quickIndices = core::kLatestQuickSampleIndices;
    static_assert(IM_ARRAYSIZE(labels) == std::size(core::kLatestQuickSampleIndices));
    const char* preview = "选择内置样本…";
    for (const auto& sample : samples) {
        if (s.sourceLabel == sample.label) {
            preview = sample.label;
            break;
        }
    }
    ButtonRow row(5.4f, IM_ARRAYSIZE(labels));
    for (int i = 0; i < IM_ARRAYSIZE(labels); ++i) {
        const size_t index = quickIndices[i];
        if (row.Button(labels[i], s.sourceLabel == samples[index].label)) {
            actions.loadBuiltinSample = static_cast<int>(index);
        }
    }
    Field("全部内置实测样本（21 份）");
    if (ImGui::BeginCombo("##allBuiltinSamples", preview)) {
        for (int i = 0; i < static_cast<int>(std::size(samples)); ++i) {
            const bool selected = s.sourceLabel == samples[i].label;
            if (ImGui::Selectable(samples[i].label, selected)) actions.loadBuiltinSample = i;
            if (selected) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    ImGui::TextWrapped("%s · %zu 帧 · 平均 %.1f FPS · SD %.3f ms", s.sourceLabel.c_str(), s.sourceFrames,
                       s.stats.avgFps, s.stats.stdDevMs);
    if (ImGui::TreeNode("导入本地 CapFrameX / PresentMon 文件")) {
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##importPath", "CapFrameX / PresentMon 文件", s.importPath.data(), s.importPath.size());
        ImGui::BeginDisabled(s.importPath.front() == '\0');
        actions.importCapture = ImGui::Button("导入", {-FLT_MIN, 0});
        ImGui::EndDisabled();
        ImGui::TreePop();
    }
}

struct WaveformEdits {
    // SliderScalar retains interaction state, not the value it wrote before mouse-up.
    double baseline = std::numeric_limits<double>::quiet_NaN();
    double avg = 0.0;

    double& Sync(double current) {
        if (baseline != current) avg = baseline = current;
        return avg;
    }
};

void FpsControls(WaveformTabState& s, ConsoleActions& actions, WaveformEdits& edits) {
    ButtonRow replay(7.5f, 2);
    if (replay.Button("设定目标帧率", !s.rawReplay) && s.rawReplay) actions.replayModeChanged = true;
    if (replay.Button("原样回放实测", s.rawReplay) && !s.rawReplay) actions.replayModeChanged = true;
    if (s.rawReplay) {
        ReplaySource(s, actions);
    } else {
        auto& o = s.options;
        auto& avgEdit = edits.Sync(o.targetAvgFps);
        if (SliderWithInput("##avgSlider", "##avgInput", "目标帧率（FPS）", avgEdit, 30.0, 1000.0,
                            "%.1f FPS", "%.1f", true) && avgEdit != o.targetAvgFps) {
            o.targetAvgFps = avgEdit;
            actions.applyFluctuationMode = s.fluctuationMode;
        }
        ImGui::TextUnformatted("波动模式（2026-12-25 CS2 实测）");
        if (EnumButtons(s.fluctuationMode, kFluctuationLabels, 4.5f)) actions.applyFluctuationMode = s.fluctuationMode;
        const auto& f = s.stats;
        if (s.fluctuationMode == core::FluctuationMode::Perfect) {
            ImGui::TextWrapped("绝对恒定：每帧 %.3f ms · 1%% Low %.1f · 抖动 SD 0.000 ms", f.avgMs, f.low1P1Fps);
        } else {
            ImGui::TextWrapped("1%% Low %.1f · 1%% High %.1f FPS · 抖动 SD %.3f ms", f.low1P1Fps, f.high1Fps, f.stdDevMs);
        }
        const auto& e = s.envelope;
        if (e.willCapHit) {
            ImGui::TextColored(kWarning, "当前 %.1f Hz 刷新率下约 %.1f%% 帧会触顶", e.displayHz,
                               100.0 * e.estimatedCapHitRatio);
            const double safeFps = core::ComputeNonCappingFps(s.fluctuationMode, e.displayHz);
            char label[96];
            std::snprintf(label, sizeof(label), "降至不撞顶上限 (%.1f FPS)", safeFps);
            actions.clampToCeiling = AccentButton(label);
        }
    }
    Status(s.status);
}

void LowLatencyControls(LatencyTabState& s) {
    ImGui::PushID("lowLatency");
    ImGui::TextUnformatted("显卡低延迟");
    ImGui::BeginDisabled(!s.telemetry.supported);
    const bool nvidia = s.telemetry.vendor == latency::LowLatencyVendor::NvidiaReflex;
    EnumButtons(s.mode, kLowLatencyLabels, 4.5f, nvidia ? -1 : 2);
    ImGui::EndDisabled();
    ImGui::PopID();
}

void DisplayControls(ConsoleState& s) {
    ImGui::TextUnformatted("显示同步");
    EnumButtons(s.latency.sync, kSyncShort, 4.0f);
    if (s.latency.sync == core::SyncMode::Fixed_VSyncOff_Tearing) {
        char notice[256];
        std::snprintf(notice, sizeof(notice), "高频重复提交缓存帧（>%.0f Hz），维持最高刷新率并产生真实撕裂。", s.latency.cap.refreshHz);
        Notice(notice, kWarning);
    }
    LowLatencyControls(s.latency);
    ImGui::TextUnformatted("靶场照明");
    constexpr const char* lighting[] = {"亮场", "暗场"};
    EnumButtons(s.osltt.lighting, lighting, 4.0f);

    auto& p = s.projection;
    ImGui::PushID("targetFaction");
    ImGui::TextUnformatted("干员靶型（CS2 默认）");
    ButtonRow factions(7.0f, core::kTargetFactionCount);
    for (const auto& faction : core::kTargetFactions) {
        if (factions.Button(faction.shortLabel, p.targetFaction == faction.id)) p.targetFaction = faction.id;
    }
    ImGui::PopID();
    ImGui::TextUnformatted("画面比例（垂直 FOV 锁定）");
    ButtonRow aspects(3.1f, core::kAspectRatioPresetCount);
    for (const auto& ratio : core::kAspectRatios) {
        if (aspects.Button(ratio.shortLabel, p.aspect == ratio.id)) p.aspect = ratio.id;
    }
    SliderWithInput("##cs2FovSlider", "##cs2FovInput", "CS2 FOV（4:3 基准）", p.cs2FovDeg,
                    core::kCs2MinFovDeg, core::kCs2MaxFovDeg, "%.1f°", "%.1f");
    const double displayAspect = p.viewportHeight > 0 ? static_cast<double>(p.viewportWidth) / p.viewportHeight
                                                      : core::kNativeMonitorAspect;
    const auto info = core::ComputeCs2ProjectionInfo(p.cs2FovDeg, p.aspect, displayAspect);
    ImGui::TextWrapped("垂直 %.1f° 锁定 · 水平 %.1f° · 横向 %.2f×", info.verticalFovDeg,
                      info.horizontalFovDeg, info.horizontalStretch);
}

void ScorePicker(ScoreTabState& s, ConsoleActions& actions) {
    constexpr const char* builtins[] = {"跟枪平移", "急停甩枪", "横移锁头", "负载扇区横扫"};
    Field("内建动作乐谱");
    actions.selectScore = ImGui::Combo("##builtins", &s.builtin, builtins, IM_ARRAYSIZE(builtins));
}

void ScorePlaybackButtons(ScoreTabState& s, ConsoleActions& actions, const char* playLabel) {
    if (ImGui::BeginTable("##playActions", 2, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextColumn();
        ImGui::BeginDisabled(s.recording || !s.canPlay || s.fixture != 0);
        actions.playScore = AccentButton(playLabel);
        ImGui::EndDisabled();
        ImGui::TableNextColumn();
        actions.stopScore = ImGui::Button("停止并复位", {-FLT_MIN, 0});
        ImGui::EndTable();
    }
}

void MouseSensitivityControls(ScoreTabState& s) {
    ImGui::PushID("mouseSens");
    ImGui::BeginDisabled(s.recording);
    if (ImGui::BeginTable("##mouseInputs", 2, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextColumn();
        ImGui::TextWrapped("鼠标灵敏度");
        ImGui::TableNextColumn();
        ImGui::TextWrapped("鼠标 DPI");
        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(-FLT_MIN);
        CommitNumberInline("##sens", s.sensitivity, 0.001, 100.0, "%.3f");
        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(-FLT_MIN);
        CommitNumberInline("##dpi", s.dpi, 1, 100000, "%d");
        ImGui::EndTable();
    }
    ImGui::EndDisabled();
    if (ImGui::BeginTable("##mouseCalc", 2, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextColumn();
        ImGui::TextColored(kSubtle, "等效 CS2 eDPI");
        ImGui::TableNextColumn();
        ImGui::TextColored(kSubtle, "等效 cm/360");
        ImGui::TableNextColumn();
        ImGui::TextColored(kAccent, "%.1f", core::ComputeCs2Edpi(s.dpi, s.sensitivity));
        ImGui::TableNextColumn();
        ImGui::TextColored(kAccent, "%.2f cm", core::ComputeCs2CmPer360(s.dpi, s.sensitivity));
        ImGui::EndTable();
    }
    ImGui::PopID();
}

void CameraControls(ConsoleState& s, ConsoleActions& actions) {
    const auto modeChanged = EnumButtons(s.uiCameraMode, kCameraLabels, 6.8f);
    if (modeChanged) {
        s.targetLock.enabled = s.uiCameraMode == UiCameraMode::TargetLock;
        s.targetLock.speedDraft.reset();
        switch (s.uiCameraMode) {
        case UiCameraMode::FreeAim:
            s.score.freeAim = true;
            actions.stopScore = true;
            actions.stopFlick = s.flick.running;
            break;
        case UiCameraMode::TargetLock:
            break;
        case UiCameraMode::SingleFlick:
            s.score.freeAim = false;
            actions.stopScore = true;
            break;
        case UiCameraMode::ScorePlayback:
            s.score.freeAim = false;
            actions.stopFlick = s.flick.running;
            break;
        }
    }
    constexpr const char* targets[] = {"近距 5 m", "中距 15 m"};
    Status(s.targetLock.status);
    switch (s.uiCameraMode) {
    case UiCameraMode::FreeAim:
        Notice("按 F1 / Tab 隐藏控制台后，鼠标控制视角、WASD 移动。");
        break;
    case UiCameraMode::TargetLock: {
        ImGui::PushID("camLock");
        auto& lock = s.targetLock;
        EnumButtons(lock.target, targets, 5.2f);
        double draft = lock.speedDraft.value_or(lock.speedScale);
        bool dragging = false;
        if (SliderWithInput("##targetSpeedSlider", "##targetSpeedInput", "移动速度", draft,
                            0.25, 4.0, "%.2f×", "%.2f", true, &dragging)) {
            lock.speedScale = draft;
        }
        if (dragging) lock.speedDraft = draft;
        else lock.speedDraft.reset();
        ImGui::Checkbox("拟人不完美锁（仅被动正弦演示）", &lock.human);
        ImGui::TextWrapped(lock.human ? "目标 X %.2f m · Yaw %.1f° · Pitch %.1f° · 固定眼位" :
                           "目标 X %.2f m · Yaw %.1f° · Pitch %.1f° · 可用 WASD 看视差",
                           lock.liveTargetX, lock.liveYawDeg, lock.livePitchDeg);
        ImGui::PopID();
        break;
    }
    case UiCameraMode::SingleFlick: {
        ImGui::PushID("camFlick");
        auto& flick = s.flick;
        SliderWithInput("##flickDurSlider", "##flickDurInput", "定位时间（秒）", flick.durationSec,
                        0.10, 3.00, "%.2f s", "%.2f");
        EnumButtons(flick.target, targets, 5.2f);
        if (ImGui::BeginTable("##flickWeights", 2, ImGuiTableFlags_SizingStretchSame)) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextWrapped("加速倍率");
            ImGui::TableNextColumn();
            ImGui::TextWrapped("减速倍率");
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            CommitNumberInline("##accel", flick.accelWeight, 0.25, 10.0, "%.2f");
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            CommitNumberInline("##decel", flick.decelWeight, 0.25, 10.0, "%.2f");
            ImGui::EndTable();
        }
        ImGui::Checkbox("循环播放", &flick.loop);
        const auto k = core::ComputeFlickKinematics({flick.target, flick.durationSec, flick.accelWeight,
                                                   flick.decelWeight, 0.5, 1.0});
        ImGui::TextWrapped("位移 %.1f° · 加速 %.0f ms / 减速 %.0f ms · 峰值 %.0f°/s", k.totalAngleDeg,
                           k.accelTimeSec * 1000.0, k.decelTimeSec * 1000.0, k.peakSpeedDegPerSec);
        if (ImGui::BeginTable("##flickActions", 2, ImGuiTableFlags_SizingStretchSame)) {
            ImGui::TableNextColumn();
            actions.triggerFlick = AccentButton(flick.running ? "重新定位 (K)" : "开始一次定位 (K)");
            ImGui::TableNextColumn();
            actions.stopFlick = ImGui::Button("复位视角", {-FLT_MIN, 0}) || actions.stopFlick;
            ImGui::EndTable();
        }
        Status(flick.status);
        ImGui::PopID();
        break;
    }
    case UiCameraMode::ScorePlayback:
        ImGui::PushID("camScore");
        ScorePicker(s.score, actions);
        ScorePlaybackButtons(s.score, actions, "倒计时回放 (Space)");
        Notice("录制或导入 .vrrscore 请前往「乐谱」页。");
        Status(s.score.status);
        ImGui::PopID();
        break;
    }
    ImGui::Separator();
    MouseSensitivityControls(s.score);
}

void FrameMonitor(WaveformTabState& s) {
    const auto& f = s.stats;
    ImGui::TextWrapped("平均 %.1f FPS · 1%% Low %.1f · 抖动 SD %.3f ms", f.avgFps, f.low1P1Fps, f.stdDevMs);
    ButtonRow plots(6.5f, 2);
    if (plots.Button("实时帧时间", !s.showPreviewPlot)) s.showPreviewPlot = false;
    if (plots.Button("波形预览", s.showPreviewPlot)) s.showPreviewPlot = true;
    const float height = 4.0f * ImGui::GetFontSize();
    if (!s.showPreviewPlot) {
        PlotMs("##live", s.liveMs, height, s.liveOffset, "等待实时帧时间样本");
        return;
    }
    const size_t count = std::min(size_t{400}, s.profile.size());
    const int maxOffset = static_cast<int>(std::min(s.profile.size() - count, static_cast<size_t>(INT_MAX - 400)));
    s.previewOffset = std::clamp(s.previewOffset, 0, maxOffset);
    if (maxOffset > 0) {
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::SliderInt("##previewOffset", &s.previewOffset, 0, maxOffset, "起始偏移 %d", kNoInput);
        if (ImGui::IsItemHovered() && ImGui::GetIO().KeyCtrl && ImGui::GetIO().MouseWheel != 0.0f) {
            ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
            const auto next = static_cast<int64_t>(s.previewOffset) -
                              static_cast<int>(ImGui::GetIO().MouseWheel * 40.0f);
            s.previewOffset = static_cast<int>(std::clamp<int64_t>(next, 0, maxOffset));
        }
    }
    PlotMs("##preview", s.profile.subspan(static_cast<size_t>(s.previewOffset), count), height);
}

void WaveformTab(ConsoleState& s, ConsoleActions& actions, WaveformEdits& edits, float scale) {
    const auto spacing = ImGui::GetStyle().ItemSpacing;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {spacing.x, spacing.y * 0.60f});
    if (BeginCard("##cardFps", "帧率与波动", scale)) FpsControls(s.wave, actions, edits);
    EndCard();
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) edits = {};
    if (BeginCard("##cardDisplay", "同步与画面", scale)) DisplayControls(s);
    EndCard();
    if (BeginCard("##cardCamera", "镜头动作", scale)) CameraControls(s, actions);
    EndCard();
    if (BeginCard("##cardMonitor", "实时帧时间", scale)) FrameMonitor(s.wave);
    EndCard();
    ImGui::PopStyleVar();
}

void LatencyTab(LatencyTabState& s, float scale) {
    const auto& t = s.telemetry;
    if (BeginCard("##cardSync", "同步与定时", scale)) {
        ImGui::TextUnformatted("显示同步");
        EnumButtons(s.sync, kSyncShort, 4.0f);
        if (s.sync == core::SyncMode::Fixed_VSyncOff_Tearing) {
            char notice[256];
            std::snprintf(notice, sizeof(notice), "高频重复提交缓存帧（>%.0f Hz），维持最高刷新率并产生真实撕裂。", s.cap.refreshHz);
            Notice(notice, kWarning);
        }
        Notice("启用 VRR 还需在显卡控制面板中开启可变刷新率。");
        constexpr const char* pacing[] = {"相位锁定", "相对间隔"};
        EnumCombo("##pacing", "CPU 定时方式", s.pacing, pacing);
        ImGui::Text("校准唤醒余量 %.3f ms", s.wakeMarginMs);
    }
    EndCard();
    if (BeginCard("##cardTelemetry", "低延迟遥测 (Reflex / Anti-Lag 2)", scale)) {
        const char* vendor = t.vendor == latency::LowLatencyVendor::NvidiaReflex ? "NVIDIA Reflex" :
            t.vendor == latency::LowLatencyVendor::AmdAntiLag2 ? "AMD Anti-Lag 2" : "无";
        ImGui::TextWrapped("后端：%s · %s · 实际模式：%s", vendor,
                           t.supported ? "设备与驱动支持" : "当前设备或驱动不可用",
                           kLowLatencyLabels[static_cast<int>(t.mode)]);
        LowLatencyControls(s);
        if (ImGui::BeginTable("##markerMetrics", 2, ImGuiTableFlags_SizingStretchSame)) {
            ImGui::TableNextColumn();
            ImGui::Text("主动等待 %llu 次", static_cast<unsigned long long>(t.calledSleepCount));
            ImGui::TableNextColumn();
            ImGui::Text("闪光标记 %llu 次", static_cast<unsigned long long>(t.flashMarkerCount));
            ImGui::TableNextColumn();
            ImGui::Text("完整标记 %llu 帧", static_cast<unsigned long long>(t.completedMarkerFrames));
            ImGui::TableNextColumn();
            ImGui::TextColored(t.pairingViolationCount ? kWarning : kSubtle, "配对违规 %llu 次",
                               static_cast<unsigned long long>(t.pairingViolationCount));
            ImGui::EndTable();
        }
        Status(s.status);
    }
    EndCard();
    if (BeginCard("##cardPcl", "PC 延迟 (PCL)", scale)) {
        if (t.pclSamplesAvailable) {
            ImGui::TextWrapped("最近 %.3f ms · 平均 %.3f ms · P99 %.3f ms", t.lastPcLatencyMs,
                               t.meanPcLatencyMs, t.p99PcLatencyMs);
            PlotMs("##pcl", std::span<const double>(t.recentPcLatencyMs), 5.4f * ImGui::GetFontSize());
        } else {
            Notice("暂无 PCL 测量数据");
        }
    }
    EndCard();
    if (BeginCard("##cardAutoCap", "Reflex 自动限帧参考", scale)) {
        Notice("H 为显示器刷新率；此处为公式估算，并非驱动实测值。");
        if (std::isfinite(s.cap.refreshHz) && s.cap.refreshHz > 0.0) {
            ImGui::Text("H = %.2f Hz", s.cap.refreshHz);
            const auto formula = [](const char* label, double fps, double margin) {
                if (std::isfinite(fps) && fps > 0.0 && std::isfinite(margin)) {
                    ImGui::TextWrapped("%s：%.3f FPS · 余量 +%.3f ms", label, fps, margin);
                } else {
                    ImGui::TextDisabled("%s：不可用", label);
                }
            };
            formula("H - H² / 3600", s.cap.formula3600Fps, s.cap.margin3600Ms);
            formula("H - H² / 4096", s.cap.formula4096Fps, s.cap.margin4096Ms);
            Notice("帧时间余量 = 1000 / 限帧值 - 1000 / H");
        } else {
            Notice("刷新率不可用，无法估算。");
        }
    }
    EndCard();
}

void WaveDetails(WaveformTabState& s, ConsoleActions& actions) {
    const auto& f = s.stats;
    if (f.count > 0) {
        ImGui::TextWrapped("1%% Low：P1 %.2f · 均值 %.2f · 积分 %.2f FPS",
                           f.low1P1Fps, f.low1AverageFps, f.low1IntegralFps);
        Notice("P1 取慢端分位；均值取最慢 1% 帧的平均帧时间；积分按最慢帧累计至总时长的 1%。");
        ImGui::TextWrapped("P01 / P50 / P99  %.3f / %.3f / %.3f ms", f.p01Ms, f.medianMs, f.p99Ms);
        ImGui::Text("ACF(1)  %.3f", f.acf1);
    } else {
        Notice("暂无可统计的波形样本");
    }
    Metric("功率谱相关系数 R", s.psdR, "");
    if (ImGui::TreeNode("算法微调")) {
        ImGui::BeginDisabled(s.rawReplay);
        auto& o = s.options;
        bool edited = NumberField("##minMs", "帧时间下限（ms）", o.minFrametimeMs,
                                  0.1, core::FpsToMs(o.targetHigh1Fps), "%.3f");
        edited |= NumberField("##maxMs", "帧时间上限（ms）", o.maxFrametimeMs,
                              core::FpsToMs(o.targetLow1Fps), 1000.0, "%.3f");
        constexpr int windows[] = {0, 101, 501, 1001};
        constexpr const char* labels[] = {"关闭", "101 帧", "501 帧", "1001 帧"};
        int window = static_cast<int>(std::lower_bound(std::begin(windows), std::end(windows) - 1,
                                                       o.detrendWindow) - std::begin(windows));
        Field("滑动中值去趋势窗口");
        if (ImGui::Combo("##detrend", &window, labels, IM_ARRAYSIZE(labels))) {
            o.detrendWindow = windows[window];
            edited = true;
        }
        edited |= ImGui::Checkbox("慢端软限幅（P99）", &o.winsorizeUpper);
        edited |= ImGui::Checkbox("快端软限幅（P01）", &o.winsorizeLower);
        edited |= NumberField("##rho", "AR(1) 相关系数", o.ar1Rho, -0.99, 0.99);
        edited |= CommitNumber("##seed", "AR(1) 随机种子", o.syntheticSeed, uint32_t{0},
                               (std::numeric_limits<uint32_t>::max)(), "%u");
        actions.profileChanged = edited;
        actions.generateAr = ImGui::Button("生成 AR(1)", {-FLT_MIN, 0});
        ImGui::EndDisabled();
        ImGui::TreePop();
    }
    Status(s.status);
}

void LoadControls(WaveformTabState& s, ConsoleActions& actions) {
    if (s.rawReplay) Notice("原样回放使用 CPU 步调，不叠加负载或卡顿。");
    ImGui::BeginDisabled(s.rawReplay);
    ButtonRow load(6.5f, 2);
    if (load.Button("CPU 步调", s.rawReplay || !s.gpuBound)) s.gpuBound = false;
    if (load.Button("GPU 满载", !s.rawReplay && s.gpuBound)) s.gpuBound = true;
    ImGui::BeginDisabled(!s.gpuBound);
    SliderWithInput("##gpuTargetSlider", "##gpuTargetInput", "目标 GPU 负载", s.gpuTargetMs,
                    0.5, 12.0, "%.2f ms", "%.2f");
    ImGui::EndDisabled();
    ImGui::Checkbox("偏航扇区平滑降帧（20°–65°）", &s.yawSector);
    ImGui::BeginDisabled(!s.yawSector);
    SliderWithInput("##fpsDropSlider", "##fpsDropInput", "扇区 FPS 降幅比例", s.fpsDropRatio,
                    0.0, 0.9, "%.2f", "%.2f");
    ImGui::EndDisabled();
    ImGui::TextUnformatted("立即注入卡顿");
    ButtonRow hitches(5.5f, 4);
    if (hitches.Button("12 ms")) actions.hitchMs = 12.0;
    if (hitches.Button("20 ms")) actions.hitchMs = 20.0;
    if (hitches.Button("33 ms")) actions.hitchMs = 33.0;
    if (hitches.Button("3 帧微卡顿")) {
        actions.hitchMs = 4.0;
        actions.hitchFrames = 3;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("连续 3 帧，每帧增加 4 ms。");
    ImGui::EndDisabled();
}

void OpticalControls(OsLttTabState& s, ConsoleActions& actions, int viewportWidth) {
    auto& f = s.flash;
    ImGui::Checkbox("启用光电测试", &f.enabled);
    ImGui::BeginDisabled(!f.enabled);
    actions.flash = AccentButton("手动触发闪光 (F)");
    ImGui::Checkbox("绘制准星", &f.drawCrosshair);
    if (ImGui::TreeNode("闪光块与准星位置")) {
        const int width = std::max(viewportWidth, 1);
        const int height = std::max(s.viewportHeight, 1);
        Notice("坐标以画面左上角为原点；请让光电探头对准闪光块。");
        IntegerField("##flashX", "闪光块 X（px）", f.x, 0, std::max(width - f.width, 0));
        IntegerField("##flashY", "闪光块 Y（px，-1 居中）", f.y, -1, std::max(height - f.height, 0));
        const int roomX = std::min(240, width - std::clamp(f.x, 0, width - 1));
        const int roomY = std::min(240, height - std::clamp(f.y, 0, height - 1));
        IntegerField("##flashW", "闪光块宽度（px）", f.width, std::min(80, roomX), roomX);
        IntegerField("##flashH", "闪光块高度（px）", f.height, std::min(80, roomY), roomY);
        DoubleSlider("##cooldown", "触发冷却", f.cooldownMs, 150.0, 300.0, "%.0f ms");
        ImGui::BeginDisabled(!f.drawCrosshair);
        IntegerField("##crosshairSize", "准星外半径（px）", f.crosshairSize,
                     std::max(f.crosshairGap + 1, 2), 128);
        IntegerField("##crosshairGap", "准星中心间隙（px）", f.crosshairGap, 0, f.crosshairSize - 1);
        IntegerField("##crosshairThickness", "准星线宽（px）", f.crosshairThickness, 1, 16);
        ImGui::EndDisabled();
        ImGui::TreePop();
    }
    ImGui::EndDisabled();
}

void SceneTab(OsLttTabState& s, WaveformTabState& wave, ConsoleActions& actions, int viewportWidth, float scale) {
    if (BeginCard("##cardOsltt", "OSLTT 光电延迟测试", scale)) OpticalControls(s, actions, viewportWidth);
    EndCard();
    if (BeginCard("##cardPresentMon", "PresentMon 5 秒采集", scale)) {
        ImGui::BeginDisabled(s.captureRunning);
        actions.capture = AccentButton(s.captureRunning ? "采集中…" : "启动 5 秒后台采集");
        ImGui::EndDisabled();
        if (ImGui::BeginTable("##captureMetrics", 2, ImGuiTableFlags_SizingStretchSame)) {
            ImGui::TableNextColumn();
            Metric("独立翻转占比", s.independentFlipRatio, "%", 100.0);
            ImGui::TableNextColumn();
            Metric("显示间隔标准差", s.displayStdDevMs, "ms");
            ImGui::TableNextColumn();
            Metric("动画总误差", s.animationErrorMs, "ms");
            ImGui::TableNextColumn();
            Metric("平均等待显示", s.untilDisplayedMs, "ms");
            ImGui::EndTable();
        }
        ImGui::BeginDisabled(!s.captureAvailable || s.captureRunning);
        ButtonRow exports(6.0f, 2);
        actions.exportCsv = exports.Button("导出 CSV");
        actions.exportJson = exports.Button("导出 JSON");
        ImGui::EndDisabled();
        Status(s.status);
    }
    EndCard();
    if (BeginCard("##cardLoad", "负载与卡顿注入", scale)) LoadControls(wave, actions);
    EndCard();
    if (BeginCard("##cardWaveDetails", "", scale)) {
        ImGui::PushID("waveDetails");
        if (ImGui::CollapsingHeader("波形统计与进阶算法")) WaveDetails(wave, actions);
        ImGui::PopID();
    }
    EndCard();
}

void ScoreTab(ScoreTabState& s, ConsoleActions& actions, float scale) {
    const bool diagnostic = !s.packetStatus.empty();
    if (diagnostic && BeginCard("##cardPacketQpc", "逐包 QPC / 乐谱证据", scale)) {
        Status(s.scoreKind);
        Notice(s.packetStatus.c_str());
        const auto& r = s.rate;
        if (ImGui::BeginTable("##packetRates", 4, ImGuiTableFlags_SizingStretchSame)) {
            const char* labels[] = {"配置 Hz", "观测包 Hz", "活动报告 Hz", "物理 USB Hz"};
            const double values[] = {r.configuredHz, r.observedPacketHz, r.activeReportHz, r.hardwarePollHz};
            for (int i = 0; i < 4; ++i) {
                ImGui::TableNextColumn(); ImGui::TextWrapped("%s", labels[i]);
                if (values[i] > 0) ImGui::Text("%.2f", values[i]); else ImGui::TextUnformatted("未知");
            }
            ImGui::EndTable();
        }
        ImGui::TextWrapped("包 %llu / 移动 %llu | 重复 tick %llu | 突发 %llu | 长间隔 %llu | 丢失 %llu",
            static_cast<unsigned long long>(r.packetCount), static_cast<unsigned long long>(r.movingCount),
            static_cast<unsigned long long>(r.duplicateTicks), static_cast<unsigned long long>(r.bursts),
            static_cast<unsigned long long>(r.longGaps), static_cast<unsigned long long>(r.dropped));
        if (r.movingSpanHz > 0) {
            ImGui::TextWrapped("250 ms 中位 %.1f Hz；IQR %.1f–%.1f Hz；活动全段 %.1f Hz",
                r.windowMedian, r.windowQ1, r.windowQ3, r.movingSpanHz);
        } else ImGui::TextUnformatted("250 ms 统计：未知");
        if (r.histogramMaxUs > 0) {
            ImGui::TextWrapped("P50 / P95 (us): %.1f / %.1f", r.intervalP50Us, r.intervalP95Us);
            ImGui::TextWrapped("众峰 (us): %.1f / %.1f / %.1f", r.intervalModesUs[0], r.intervalModesUs[1], r.intervalModesUs[2]);
            ImGui::PlotHistogram("##packetIntervals",r.intervalHistogram.data(),
                static_cast<int>(r.intervalHistogram.size()),0,nullptr,0,FLT_MAX,{-FLT_MIN,50 * scale});
            ImGui::Text("%.1f us",r.histogramMinUs);
            char end[48];
            std::snprintf(end,sizeof(end),"%.1f us",r.histogramMaxUs);
            const auto right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
            ImGui::SameLine(std::max(ImGui::GetCursorPosX(),right - ImGui::CalcTextSize(end).x));
            ImGui::TextUnformatted(end);
        } else ImGui::TextUnformatted("输入间隔：未知");
    }
    if (diagnostic) EndCard();
    if (BeginCard("##cardScorePlay", "内建乐谱与回放", scale)) {
        ScorePicker(s, actions);
        constexpr const char* descriptions[] = {
            "平滑平移，检查跟枪时的运动清晰度。", "模拟入点后急停并甩枪。",
            "横向移动时保持瞄准高度。", "横扫负载扇区，观察降帧过渡。",
        };
        Notice(descriptions[s.builtin]);
        if (s.bound) {
            ImGui::Checkbox("原始帧前缀（否则按事件时刻）", &s.originalCuts);
        } else {
        constexpr const char* modes[] = {"平滑样条", "原始离散计数"};
        EnumCombo("##playMode", "回放采样方式", s.mode, modes);
        Field("虚拟采样率");
        constexpr const char* rates[] = {"原始采样（关闭）", "125 Hz", "250 Hz", "500 Hz", "1000 Hz"};
        constexpr int hz[] = {0, 125, 250, 500, 1000};
        int index = 0;
        for (int i = 1; i < IM_ARRAYSIZE(hz); ++i) if (s.downsampleHz == hz[i]) index = i;
        char customHz[32];
        const char* current = rates[index];
        if (index == 0 && s.downsampleHz > 0) {
            std::snprintf(customHz, sizeof(customHz), "%d Hz", s.downsampleHz);
            current = customHz;
        }
        if (ImGui::BeginCombo("##rate", current)) {
            for (int i = 0; i < IM_ARRAYSIZE(hz); ++i) {
                if (ImGui::Selectable(rates[i], s.downsampleHz == hz[i])) s.downsampleHz = hz[i];
            }
            ImGui::EndCombo();
        }
        }
        ScorePlaybackButtons(s, actions, "倒计时 1.0 s 回放");
    }
    EndCard();
    if (BeginCard("##cardScoreFiles", "鼠标录制与文件", scale)) {
        MouseSensitivityControls(s);
        actions.recordScore = AccentButton(s.recording ? "停止录制" : "开始录制");
        Field(".vrrscore 文件路径（UTF-8）");
        if (ImGui::InputText("##scorePath", s.path.data(), s.path.size())) s.overwrite = false;
        if (diagnostic) {
            if (!s.resolvedPath.empty()) Notice(s.resolvedPath.c_str());
            ImGui::BeginDisabled(s.fixture != 0);
            actions.browseScore = ImGui::Button("选择路径…");
            if (actions.browseScore) s.overwrite = false;
            ImGui::SameLine();
            ImGui::Checkbox("确认覆盖目标文件（不能覆盖导入源）", &s.overwrite);
            CommitNumberInline("##configuredReportHz", s.configuredHz, 0.0, 100000.0, "%.0f Hz");
            ImGui::SameLine(); ImGui::TextUnformatted("设备配置率（0 = 未知）");
            if (!s.legacyPath.empty()) Notice(s.legacyPath.c_str());
            ImGui::BeginDisabled(s.legacyPath.empty());
            actions.importLegacyScore = ImGui::Button("只读导入旧位置");
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(s.bound);
            actions.bindLegacy = ImGui::Button("按当前镜头/靶手动配准为新副本");
            ImGui::EndDisabled();
            ImGui::EndDisabled();
        }
        ButtonRow files(6.5f, 2);
        ImGui::BeginDisabled(s.path.front() == '\0');
        actions.saveScore = files.Button(s.recording ? "停止并保存" : "保存");
        ImGui::BeginDisabled(s.recording);
        actions.loadScore = files.Button("载入");
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        Status(s.status);
    }
    EndCard();
}

bool BlindInProgress(core::BlindPhase phase) {
    return phase != core::BlindPhase::Idle && phase != core::BlindPhase::Complete;
}

bool BlindFrameRateConfig(BlindTabState& s, double displayHz) {
    constexpr struct {
        const char* label;
        double test;
        double ref;
    } pairs[] = {{"240 vs 360", 360.0, 240.0}, {"240 vs 480", 480.0, 240.0}, {"300 vs 540", 540.0, 300.0}};
    int pairIndex = -1;
    ButtonRow quickPairs(6.6f, IM_ARRAYSIZE(pairs));
    for (int i = 0; i < IM_ARRAYSIZE(pairs); ++i) {
        const auto& pair = pairs[i];
        if (quickPairs.Button(pair.label, s.fpsTest == pair.test && s.fpsRef == pair.ref)) pairIndex = i;
    }
    if (ImGui::BeginTable("##blindFps", 2, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextWrapped("测试帧率 (FPS)");
        ImGui::TableNextColumn();
        ImGui::TextWrapped("对照帧率 (FPS)");
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(-FLT_MIN);
        CommitNumberInline("##blindFpsTest", s.fpsTest, 30.0, 1000.0, "%.2f");
        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(-FLT_MIN);
        CommitNumberInline("##blindFpsRef", s.fpsRef, 30.0, 1000.0, "%.2f");
        ImGui::EndTable();
    }
    // Apply after any input commits on blur so a selected pair wins over the previous draft.
    if (pairIndex >= 0) {
        s.fpsTest = pairs[pairIndex].test;
        s.fpsRef = pairs[pairIndex].ref;
    }
    ImGui::TextUnformatted("共用同步模式");
    EnumButtons(s.fpsSharedSync, kSyncShort, 4.0f);
    ImGui::TextUnformatted("共用波动模式");
    EnumButtons(s.fpsFluctuationMode, kFluctuationLabels, 4.5f);

    const bool validFps = std::isfinite(s.fpsTest) && std::isfinite(s.fpsRef);
    const bool distinctFps = validFps && std::abs(s.fpsTest - s.fpsRef) >= 1.0;
    if (!validFps) {
        Notice("请输入有效的测试帧率和对照帧率。", kWarning);
    } else if (!distinctFps) {
        Notice("测试帧率与对照帧率至少需相差 1 FPS。", kWarning);
    }
    if (validFps && displayHz > 0.0 && std::max(s.fpsTest, s.fpsRef) > displayHz) {
        char warning[128];
        std::snprintf(warning, sizeof(warning), "至少一个目标帧率超过显示器刷新率（%.1f Hz），仍可开始。", displayHz);
        Notice(warning, kWarning);
    }
    return distinctFps;
}

void BlindConfig(BlindTabState& s, ConsoleActions& actions, std::span<const core::ExperimentPreset> presets,
                 TargetLockState& targetLock, const ScoreTabState& score, const FlickDemoState& flick,
                 const DisplayProjectionState& projection) {
    ImGui::TextUnformatted("对比维度");
    constexpr const char* comparisons[] = {"同步模式对比", "帧率对比"};
    EnumButtons(s.comparisonKind, comparisons, 7.5f);
    ImGui::TextUnformatted("试验协议");
    constexpr const char* protocols[] = {"2AFC · 双选偏好", "ABX · 匹配辨别"};
    EnumButtons(s.protocol, protocols, 8.0f);
    ImGui::TextUnformatted("试验轮数");
    ButtonRow rounds(4.0f, 2);
    if (rounds.Button("24", s.totalRounds == 24)) s.totalRounds = 24;
    if (rounds.Button("30", s.totalRounds == 30)) s.totalRounds = 30;
    ImGui::TextUnformatted("盲测镜头");
    constexpr const char* viewModes[] = {"乐谱横扫", "锁移动靶", "一次定位", "追头跟枪"};
    const auto previousCamera = s.cameraMode;
    if (EnumButtons(s.cameraMode, viewModes, 5.2f) && previousCamera == core::BlindCameraMode::TargetLock &&
        s.cameraMode != core::BlindCameraMode::TargetLock && targetLock.human) {
        targetLock.human = false;
        targetLock.status = "已解除拟人锁：盲测镜头已离开被动移动靶锁定。";
        s.status = targetLock.status;
    }
    if (s.cameraMode == core::BlindCameraMode::TargetLock) {
        ImGui::Checkbox("拟人不完美锁（同题共享轨迹）", &targetLock.human);
        ImGui::TextWrapped("继承：%s · 速度 %.2f×", core::GetMovingTargetDesc(targetLock.target).label,
                           targetLock.speedScale);
    } else if (s.cameraMode == core::BlindCameraMode::SingleFlick) {
        ImGui::TextWrapped("继承：%s · %.2f s · 加/减 %.2f:%.2f", core::GetStaticTargetDesc(flick.target).label,
                           flick.durationSec, flick.accelWeight, flick.decelWeight);
    } else if (s.cameraMode == core::BlindCameraMode::HeadTrack) {
        constexpr const char* targets[] = {"近距 5m", "中距 15m"};
        EnumButtons(targetLock.target, targets, 5.2f);
        DoubleSlider("##blindTargetSpeed", "移动速度", targetLock.speedScale, 0.25, 4.0, "%.2f×");
        ImGui::TextWrapped("CS2 灵敏度 %.3f · DPI %d · %.2f cm/360", score.sensitivity, score.dpi,
                           core::ComputeCs2CmPer360(score.dpi, score.sensitivity));
    }
    ImGui::TextWrapped("画面：CS2 FOV %.1f° · %s · %s", projection.cs2FovDeg,
                       core::GetAspectRatioDesc(projection.aspect).shortLabel,
                       core::GetTargetFactionDesc(projection.targetFaction).shortLabel);
    bool canStart = true;
    if (s.comparisonKind == core::BlindComparisonKind::FrameRate) {
        ImGui::TextUnformatted("帧率组合");
        canStart = BlindFrameRateConfig(s, presets[0].displayHz);
    } else {
        ImGui::TextUnformatted("实验预设");
        const char* const names[] = {"Exp-1", "Exp-2", "Exp-3", "Exp-4", "Exp-5"};
        ButtonRow row(4.5f, IM_ARRAYSIZE(names));
        for (int i = 0; i < IM_ARRAYSIZE(names); ++i) {
            if (row.Button(names[i], s.preset == i)) s.preset = i;
        }
        const bool hasSource = !s.importedSourceName.empty();
        ImGui::BeginDisabled(!hasSource);
        ImGui::Checkbox("使用当前波形", &s.useImportedWaveform);
        ImGui::EndDisabled();
        if (!hasSource) Notice("当前没有实测波形；将使用实验预设。");

        const auto& preset = presets[static_cast<size_t>(s.preset)];
        const char* load = preset.gpuBound ? "GPU 满载" : "CPU 步调";
        if (hasSource && s.useImportedWaveform) {
            ImGui::TextWrapped("来源：%s · %s（%.1f FPS）· %s", s.importedSourceName.c_str(),
                               s.importedRawReplay ? "原样 1:1" : "保序映射", s.importedAvgFps, load);
        } else {
            ImGui::TextWrapped("目标 %.1f FPS · %s · %s", preset.targetAvgFps,
                               kStabilityLabels[static_cast<int>(preset.stability)], load);
        }
        const char* modeA = kSyncLabels[static_cast<int>(preset.modeA)];
        const char* modeB = kSyncLabels[static_cast<int>(preset.modeB)];
        if (preset.allowHitch) ImGui::TextWrapped("%s 对照 %s · 卡顿 %.0f ms", modeA, modeB, preset.hitchMs);
        else ImGui::TextWrapped("%s 对照 %s · 无注入卡顿", modeA, modeB);
    }
    Notice("每段测量前含 3 秒倒计时（移动靶固定在最左侧），含约 20% 对照轮。");
    ImGui::BeginDisabled(!canStart);
    actions.startBlind = AccentButton("开始正式盲测");
    ImGui::EndDisabled();
    Status(s.status);
}

void BlindResults(const BlindTabState& s, ConsoleActions& actions) {
    if (s.result) {
        const auto& result = *s.result;
        ImGui::Text("已完成  %d / %d 轮", s.completedRounds, result.totalTrials);
        ImGui::TextWrapped("测试条件：%s", s.testConditionLabel.c_str());
        ImGui::TextWrapped("对照条件：%s", s.referenceConditionLabel.c_str());
        const auto& b = result.binomial;
        ImGui::Text("总计 %d 轮 · 正式 %d · 对照 %d", result.totalTrials, result.realTrials, result.catchTrials);
        ImGui::Text("对照轮比例  %.1f%%", result.catchRatio * 100.0);
        if (b.trials > 0) {
            ImGui::Text("命中率  %d / %d（%.1f%%）", b.successes, b.trials, b.accuracy * 100.0);
            ImGui::TextWrapped("精确二项检验  单侧 p = %.4g   %s", b.oneSidedP,
                               b.oneSidedP < 0.05 ? "显著（p < 0.05）" : "不显著（p ≥ 0.05）");
            ImGui::TextWrapped("双侧 p = %.4g   %s", b.twoSidedP,
                               b.significantTwoSided05 ? "显著（p < 0.05）" : "不显著");
            ImGui::Text("d'（2AFC 换算）  %.3f", result.dPrime);
        } else {
            Notice("无正式作答，无法检验。");
        }
        ImGui::Text("对照轮 B 选择比例  %.1f%%", result.orderBiasBRatio * 100.0);
        if (result.orderBiasWarning) Notice("注意：对照轮出现顺序偏差。", kWarning);
        if (result.hasTrackingSummary) {
            Section("追头跟枪（测试 vs 对照）");
            ImGui::TextWrapped("平均得分：%.1f vs %.1f（差值 %+.1f）", result.meanScoreTest, result.meanScoreRef,
                               result.meanScoreTest - result.meanScoreRef);
            ImGui::TextWrapped("平均锁头：%.1f%% vs %.1f%%", result.meanOnHeadPctTest, result.meanOnHeadPctRef);
            ImGui::TextWrapped("平均 RMS 误差：%.2f° vs %.2f°", result.meanRmsErrDegTest, result.meanRmsErrDegRef);
        }
        if (s.regression) {
            const auto& fit = *s.regression;
            ImGui::Text("线性回归  斜率 %.4g / 截距 %.4g", fit.slope, fit.intercept);
            ImGui::Text("r = %.4f   R² = %.4f", fit.r, fit.rSquared);
        } else {
            Notice("线性回归不可用：待采集动画误差关联数据。");
        }
        ButtonRow exports(6.0f, 2);
        actions.exportBlindCsv = exports.Button("导出 CSV");
        actions.exportBlindJson = exports.Button("导出 JSON");
    } else {
        Notice("完成试验后显示统计；作答期间不显示结果。");
    }
}

void BlindTab(ConsoleState& s, ConsoleActions& actions, std::span<const core::ExperimentPreset> presets, float scale) {
    if (BlindInProgress(s.blind.phase)) return;
    const auto spacing = ImGui::GetStyle().ItemSpacing;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {spacing.x, spacing.y * 0.75f});
    if (BeginCard("##cardBlindConfig", "盲测配置", scale)) {
        BlindConfig(s.blind, actions, presets, s.targetLock, s.score, s.flick, s.projection);
    }
    EndCard();
    if (BeginCard("##cardBlindResults", "盲测结果与导出", scale)) BlindResults(s.blind, actions);
    EndCard();
    ImGui::PopStyleVar();
}

void ConsoleHeader(const ConsoleState& s) {
    ImGui::TextColored(kAccent, "VRR 实验台");
    constexpr const char* shortcuts = "F1/Tab 隐藏 · Esc 退出";
    const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    ImGui::SameLine();
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), right - ImGui::CalcTextSize(shortcuts).x));
    ImGui::TextDisabled("%s", shortcuts);

    char fps[64];
    if (s.wave.rawReplay) std::snprintf(fps, sizeof(fps), "原样 %.0f FPS", s.wave.stats.avgFps);
    else std::snprintf(fps, sizeof(fps), "%.1f FPS (%s)", s.wave.options.targetAvgFps,
                       kFluctuationLabels[static_cast<int>(s.wave.fluctuationMode)]);
    constexpr const char* cameras[] = {"自由视角", "锁移动靶", "一次定位", "乐谱回放"};
    ImGui::PushStyleColor(ImGuiCol_Text, kSubtle);
    const auto& projection = s.boundProjection ? *s.boundProjection : s.projection;
    ImGui::TextWrapped("%s · %s · %s · FOV %.0f° · %s%s · %s", fps, kSyncShort[static_cast<int>(s.latency.sync)],
                       core::GetAspectRatioDesc(projection.aspect).shortLabel, projection.cs2FovDeg,
                       s.boundProjection ? "绑定: " : "", projection.targetFaction == core::TargetFaction::T ? "T" : "CT",
                       cameras[static_cast<int>(s.boundProjection ? UiCameraMode::ScorePlayback : s.uiCameraMode)]);
    ImGui::PopStyleColor();
    ImGui::Spacing();
}

void Rating(const char* id, const char* label, int& value) {
    const char* const names[] = {"0 · 未作答", "1", "2", "3", "4", "5", "6", "7"};
    value = std::clamp(value, 0, 7);
    Field(label);
    ImGui::Combo(id, &value, names, IM_ARRAYSIZE(names));
}

void VoteModal(BlindTabState& s, ConsoleActions& actions, ImVec2 display, bool newRound) {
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
        ImGui::TextColored(kAccent, "第 %d / %d 轮", s.completedRounds + 1, s.totalRounds);
        Notice(abx ? "判断 X 与 A、B 中的哪一段相同。" : "在 A、B 两段中选择感觉更流畅的一段。");
        {
            ButtonRow choices(7.0f);
            if (choices.Button(abx ? "X 与 A 相同" : "A 更流畅", s.choice == 0)) s.choice = 0;
            if (choices.Button(abx ? "X 与 B 相同" : "B 更流畅", s.choice == 1)) s.choice = 1;
        }
        if (s.hud.lastTrialHasTracking) {
            if (abx && s.hud.lastHasX) {
                ImGui::TextWrapped("追头得分：A %.0f · B %.0f · X %.0f", s.hud.lastScoreA, s.hud.lastScoreB,
                                   s.hud.lastScoreX);
            } else {
                ImGui::TextWrapped("追头得分：A %.0f · B %.0f", s.hud.lastScoreA, s.hud.lastScoreB);
            }
        }
        Section("可选流畅度评分");
        Notice("1 最低，7 最高；0 表示未作答，不影响提交选择。");
        Rating("##ratingA", "A 段评分", s.ratingA);
        Rating("##ratingB", "B 段评分", s.ratingB);
        ImGui::Spacing();
        ButtonRow controls(7.0f);
        ImGui::BeginDisabled(s.choice != 0 && s.choice != 1);
        actions.voteBlind = controls.Button("提交并进入下一轮");
        ImGui::EndDisabled();
        actions.abortBlind = controls.Button("中止试验");
        if (actions.voteBlind || actions.abortBlind) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::End();
}

void BlindHudOverlay(const BlindTabState& s, ImVec2 display, float scale) {
    const auto& hud = s.hud;
    if (!hud.isCountdown && !hud.isHeadTrack) return;
    constexpr const char* segments[] = {"A", "B", "X"};
    const char* segment = hud.segmentIndex >= 0 && hud.segmentIndex < IM_ARRAYSIZE(segments)
        ? segments[hud.segmentIndex] : "?";
    constexpr auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
        ImGuiWindowFlags_AlwaysAutoResize;
    const ImVec2 padding{12.0f * scale, 6.0f * scale};
    const float maxTextWidth = std::max(1.0f, display.x - 2.0f * (padding.x + 6.0f * scale));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, padding);
    ImGui::SetNextWindowPos({display.x * 0.5f, display.y * (hud.isCountdown ? 0.16f : 0.05f)},
                            ImGuiCond_Always, {0.5f, 0.0f});
    ImGui::SetNextWindowBgAlpha(0.90f);
    if (ImGui::Begin(hud.isCountdown ? "##blindCountdownHud" : "##blindTrackingHud", nullptr, flags)) {
        const float left = ImGui::GetCursorPosX();
        ImGui::PushTextWrapPos(left + maxTextWidth);
        if (hud.isCountdown) {
            char round[96];
            std::snprintf(round, sizeof(round), "第 %d / %d 轮 · 准备片段 %s", s.completedRounds + 1,
                          s.totalRounds, segment);
            constexpr const char* tip = "移动靶已固定在最左侧";
            const float width = std::min(maxTextWidth, std::max(ImGui::CalcTextSize(round).x, ImGui::CalcTextSize(tip).x));
            const auto centered = [&](const char* text, const ImVec4& color) {
                ImGui::SetCursorPosX(left + std::max(0.0f, (width - ImGui::CalcTextSize(text).x) * 0.5f));
                ImGui::TextColored(color, "%s", text);
            };
            centered(round, kSubtle);
            char digit[16];
            std::snprintf(digit, sizeof(digit), "%d", std::max(1, static_cast<int>(std::ceil(hud.remainingSec))));
            ImGui::SetWindowFontScale(2.4f);
            centered(digit, kAccent);
            ImGui::SetWindowFontScale(1.0f);
            centered(tip, kSubtle);
        } else {
            constexpr ImVec4 gold{1.0f, 0.84f, 0.12f, 1.0f};
            ImGui::TextColored(hud.onHead ? gold : kAccent, "片段 %s · 得分 %.0f · 锁头 %.0f%% · 剩余 %.1f s",
                               segment, hud.trackScore, hud.trackOnHeadPct, hud.remainingSec);
        }
        ImGui::PopTextWrapPos();
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

bool ButtonRelease(UINT message) {
    return message == WM_LBUTTONUP || message == WM_RBUTTONUP ||
           message == WM_MBUTTONUP || message == WM_XBUTTONUP;
}

} // namespace

struct DebugConsoleUI::Impl {
    enum class Input { Hidden, Normal, Vote, Hud };

    ImGuiContext* imgui = nullptr;
    render::Dx12Context* dx = nullptr;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> heap;
    UINT descriptorSize = 0;
    uint64_t freeDescriptors = ~uint64_t{0};
    bool win32Ready = false;
    bool rendererReady = false;
    ImGuiStyle baseStyle;
    float scale = 1.0f;
    ConsoleTab tab = ConsoleTab::Waveform;
    bool resetScroll = false;
    Input input = Input::Hidden;
    bool drawReady = false;
    bool wantsMouse = false;
    bool wantsKeyboard = false;
    int ballotRound = -1;
    WaveformEdits waveformEdits;
    std::vector<core::ExperimentPreset> blindPresets;

    ~Impl() {
        if (!imgui) return;
        if (dx && rendererReady) dx->WaitForGpuIdle();
        CurrentContext current(imgui);
        if (rendererReady) ImGui_ImplDX12_Shutdown();
        if (win32Ready) ImGui_ImplWin32_Shutdown();
        if (current.previous == imgui) current.previous = nullptr;
        ImGui::DestroyContext(imgui);
    }

    static void Allocate(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE* cpu,
                         D3D12_GPU_DESCRIPTOR_HANDLE* gpu) {
        auto& self = *static_cast<Impl*>(info->UserData);
        assert(self.freeDescriptors != 0);
        if (self.freeDescriptors == 0) {
            *cpu = {};
            *gpu = {};
            return;
        }
        const auto slot = static_cast<UINT>(std::countr_zero(self.freeDescriptors));
        self.freeDescriptors &= ~(uint64_t{1} << slot);
        *cpu = self.heap->GetCPUDescriptorHandleForHeapStart();
        *gpu = self.heap->GetGPUDescriptorHandleForHeapStart();
        cpu->ptr += static_cast<SIZE_T>(self.descriptorSize) * slot;
        gpu->ptr += static_cast<UINT64>(self.descriptorSize) * slot;
    }

    static void Free(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE cpu,
                     D3D12_GPU_DESCRIPTOR_HANDLE gpu) {
        auto& self = *static_cast<Impl*>(info->UserData);
        const SIZE_T start = self.heap->GetCPUDescriptorHandleForHeapStart().ptr;
        const UINT64 gpuStart = self.heap->GetGPUDescriptorHandleForHeapStart().ptr;
        assert(cpu.ptr >= start && gpu.ptr >= gpuStart);
        const SIZE_T delta = cpu.ptr - start;
        const SIZE_T slot = delta / self.descriptorSize;
        if (delta % self.descriptorSize != 0 || slot >= kDescriptorCount || gpu.ptr - gpuStart != delta) {
            assert(false && "ImGui descriptor not owned by the console heap");
            return;
        }
        const uint64_t bit = uint64_t{1} << slot;
        assert((self.freeDescriptors & bit) == 0);
        self.freeDescriptors |= bit;
    }
};

DebugConsoleUI::DebugConsoleUI() = default;
DebugConsoleUI::~DebugConsoleUI() = default;

bool DebugConsoleUI::Initialize(render::Dx12Context& ctx, HWND hwnd, std::string* outError) {
    if (outError) outError->clear();
    if (impl_) return true;
    const auto fail = [outError](const char* error) {
        if (outError) *outError = error;
        return false;
    };
    auto impl = std::make_unique<Impl>();
    impl->dx = &ctx;
    impl->blindPresets = core::CreateExperimentPresetsForDisplay(ctx.GetAdapterInfo().refreshHz);
    D3D12_DESCRIPTOR_HEAP_DESC desc{};
    desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    desc.NumDescriptors = kDescriptorCount;
    desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(ctx.GetDevice()->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&impl->heap)))) {
        return fail("ImGui DX12: failed to create shader-visible SRV heap");
    }
    impl->descriptorSize = ctx.GetDevice()->GetDescriptorHandleIncrementSize(desc.Type);

    IMGUI_CHECKVERSION();
    ImGuiContext* previous = ImGui::GetCurrentContext();
    impl->imgui = ImGui::CreateContext();
    CurrentContext current(impl->imgui);
    current.previous = previous;
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    if (!IsWindowVisible(hwnd)) io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    io.SetAppAcceptingEvents(false);
    ApplyTheme(impl->baseStyle);
    ImGui::GetStyle() = impl->baseStyle;
    if (!LoadFonts(*io.Fonts)) return fail("ImGui: failed to build font atlas");
    if (!ImGui_ImplWin32_Init(hwnd)) return fail("ImGui: Win32 backend initialization failed");
    impl->win32Ready = true;

    ImGui_ImplDX12_InitInfo init{};
    init.Device = ctx.GetDevice();
    init.CommandQueue = ctx.GetCommandQueue();
    init.NumFramesInFlight = static_cast<int>(ctx.GetBufferCount());
    init.RTVFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
    init.DSVFormat = DXGI_FORMAT_UNKNOWN;
    init.UserData = impl.get();
    init.SrvDescriptorHeap = impl->heap.Get();
    init.SrvDescriptorAllocFn = &Impl::Allocate;
    init.SrvDescriptorFreeFn = &Impl::Free;
    if (!ImGui_ImplDX12_Init(&init)) return fail("ImGui: DX12 backend initialization failed");
    impl->rendererReady = true;
    impl_ = std::move(impl);
    return true;
}

LRESULT DebugConsoleUI::HandleMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (!impl_) return 0;
    const bool passive = impl_->input == Impl::Input::Hidden || impl_->input == Impl::Input::Hud;
    // Hidden and HUD-only frames don't consume input events. Still release backend-owned mouse
    // capture and maintain Win32 focus / tracking bookkeeping.
    if (passive && !ButtonRelease(message) && message != WM_MOUSELEAVE && message != WM_NCMOUSELEAVE &&
        message != WM_KILLFOCUS && message != WM_SETFOCUS && message != WM_INPUTLANGCHANGE) return 0;
    CurrentContext current(impl_->imgui);
    const auto handled = ImGui_ImplWin32_WndProcHandler(hwnd, message, wParam, lParam);
    if (passive) ImGui::GetIO().ClearEventsQueue();
    if (message == WM_KEYDOWN && wParam == VK_ESCAPE) {
        if (impl_->input == Impl::Input::Vote ||
            (impl_->input == Impl::Input::Normal &&
             (ImGui::GetIO().WantTextInput || ImGui::IsAnyItemActive() ||
              ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)))) {
            return 1;
        }
    }
    return passive ? 0 : handled;
}

ConsoleActions DebugConsoleUI::Build(ConsoleState& state, bool voteOnly) {
    return Build(state, voteOnly ? ConsoleUiMode::VoteOnly : ConsoleUiMode::Normal);
}

ConsoleActions DebugConsoleUI::Build(ConsoleState& state, ConsoleUiMode mode) {
    ConsoleActions actions;
    if (!impl_) return actions;
    const bool voteOnly = mode == ConsoleUiMode::VoteOnly;
    const bool hudOnly = mode == ConsoleUiMode::BlindHudOnly;
    if ((voteOnly && state.blind.phase != core::BlindPhase::AwaitResponse) ||
        (hudOnly && !state.blind.hud.active) ||
        (!voteOnly && !hudOnly && BlindInProgress(state.blind.phase))) {
        SkipFrame();
        return actions;
    }
    auto& ui = *impl_;
    ui.drawReady = ui.wantsMouse = ui.wantsKeyboard = false;
    CurrentContext current(ui.imgui);
    auto& io = ImGui::GetIO();
    const auto input = hudOnly ? Impl::Input::Hud : (voteOnly ? Impl::Input::Vote : Impl::Input::Normal);
    const bool changedMode = input != ui.input;
    if (changedMode) {
        io.ClearEventsQueue();
        io.ClearInputKeys();
        io.ClearInputMouse();
        io.SetAppAcceptingEvents(!hudOnly);
        // Outside a vote, keep application shortcuts available when no control owns input.
        if (voteOnly) io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        else io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
        ui.input = input;
    }
    ImGui_ImplDX12_NewFrame();
    // The passive HUD must not override the application's hidden cursor.
    const auto configFlags = io.ConfigFlags;
    if (hudOnly) io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    ImGui_ImplWin32_NewFrame();
    io.ConfigFlags = configFlags;
    const ImVec2 display = io.DisplaySize;
    if (display.x <= 24.0f || display.y <= 24.0f) {
        SkipFrame();
        return actions;
    }
    const float scale = std::clamp(std::min(display.y / 1000.0f, display.x / 1100.0f), 0.76f, 1.0f);
    if (scale != ui.scale) {
        ui.scale = scale;
        ImGui::GetStyle() = ui.baseStyle;
        ImGui::GetStyle().ScaleAllSizes(scale);
        io.FontGlobalScale = scale;
    }
    ImGui::NewFrame();
    if (changedMode) ImGui::SetWindowFocus(nullptr);

    if (hudOnly) {
        ui.ballotRound = -1;
        BlindHudOverlay(state.blind, display, scale);
    } else if (voteOnly) {
        const int round = state.blind.completedRounds;
        VoteModal(state.blind, actions, display, changedMode || round != ui.ballotRound);
        ui.ballotRound = round;
        ui.wantsMouse = ui.wantsKeyboard = true;
    } else {
        ui.ballotRound = -1;
        const float pad = 12.0f * scale;
        const float width = std::min(520.0f * scale, display.x * 0.44f - pad);
        ImGui::SetNextWindowPos({pad, pad}, ImGuiCond_Always);
        ImGui::SetNextWindowSize({width, display.y - 2.0f * pad}, ImGuiCond_Always);
        ImGui::SetNextWindowBgAlpha(kPanelAlpha);
        if (ImGui::Begin("##vrrConsole", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
            ImGuiWindowFlags_NoFocusOnAppearing)) {
            ConsoleHeader(state);

            const float available = ImGui::GetContentRegionAvail().x;
            const auto& style = ImGui::GetStyle();
            const float gap = style.ItemSpacing.x;
            const float tabWidth = ImGui::CalcTextSize("控制台").x + 2.0f * style.FramePadding.x;
            const int columns = std::clamp(static_cast<int>((available + gap) / (tabWidth + gap)), 1, 5);
            const TabInfo* active = &kTabs[0];
            for (int i = 0; i < IM_ARRAYSIZE(kTabs); ++i) {
                const TabInfo& tab = kTabs[i];
                if (i % columns != 0) ImGui::SameLine();
                if (ui.tab == tab.id) {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                    ImGui::PushStyleColor(ImGuiCol_Text, kAccent);
                }
                const bool selected = ui.tab == tab.id;
                const bool pressed = ImGui::Button(tab.label, {(available - (columns - 1) * gap) / columns, 0});
                if (selected) ImGui::PopStyleColor(2);
                if (pressed && !selected) {
                    ui.tab = tab.id;
                    ui.waveformEdits = {};
                }
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", tab.title);
            }
            for (const TabInfo& tab : kTabs) if (tab.id == ui.tab) active = &tab;
            ImGui::Spacing();
            if (ui.resetScroll) {
                ImGui::SetNextWindowScroll({-1.0f, 0.0f});
                ui.resetScroll = false;
            }
            ImGui::PushStyleColor(ImGuiCol_ChildBg, {0.0f, 0.0f, 0.0f, 0.0f});
            const bool showTab = ImGui::BeginChild(active->scrollId, {0, 0}, ImGuiChildFlags_None,
                                                   ImGuiWindowFlags_AlwaysVerticalScrollbar);
            ImGui::PopStyleColor();
            if (showTab) {
                switch (ui.tab) {
                case ConsoleTab::Waveform: WaveformTab(state, actions, ui.waveformEdits, scale); break;
                case ConsoleTab::Latency: LatencyTab(state.latency, scale); break;
                case ConsoleTab::Scene: SceneTab(state.osltt, state.wave, actions, state.projection.viewportWidth, scale); break;
                case ConsoleTab::Score: ScoreTab(state.score, actions, scale); break;
                case ConsoleTab::Blind: BlindTab(state, actions, ui.blindPresets, scale); break;
                }
            }
            ImGui::EndChild();
            ui.wantsMouse = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows |
                                                   ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
        }
        ImGui::End();
        ui.wantsMouse |= io.WantCaptureMouse;
        ui.wantsKeyboard = io.WantCaptureKeyboard || io.WantTextInput || ImGui::IsAnyItemActive();
    }
    ImGui::Render();
    ui.drawReady = true;
    return actions;
}

void DebugConsoleUI::Render(render::Dx12Context& ctx) {
    if (!impl_ || !impl_->drawReady) return;
    impl_->drawReady = false;
    CurrentContext current(impl_->imgui);
    auto* cmd = ctx.GetCommandList();
    ID3D12DescriptorHeap* heaps[] = {impl_->heap.Get()};
    cmd->SetDescriptorHeaps(1, heaps);
    const auto rtv = ctx.GetCurrentBackBufferRtv();
    cmd->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), cmd);
}

bool DebugConsoleUI::WantsMouse() const { return impl_ && impl_->wantsMouse; }
bool DebugConsoleUI::WantsKeyboard() const { return impl_ && impl_->wantsKeyboard; }
ConsoleTab DebugConsoleUI::ActiveTab() const { return impl_ ? impl_->tab : ConsoleTab::Waveform; }

void DebugConsoleUI::SelectTab(ConsoleTab tab) {
    if (impl_) {
        impl_->tab = tab;
        impl_->resetScroll = true;
    }
}

void DebugConsoleUI::SkipFrame() {
    if (!impl_) return;
    auto& ui = *impl_;
    ui.drawReady = ui.wantsMouse = ui.wantsKeyboard = false;
    ui.ballotRound = -1;
    if (ui.input == Impl::Input::Hidden) return;
    ui.waveformEdits = {};
    ui.input = Impl::Input::Hidden;
    CurrentContext current(ui.imgui);
    auto& io = ImGui::GetIO();
    io.SetAppAcceptingEvents(false);
    io.ClearEventsQueue();
    io.ClearInputKeys();
    io.ClearInputMouse();
}

} // namespace vrr::ui
