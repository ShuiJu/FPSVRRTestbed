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
constexpr ImVec4 kCapWarning{1.0f, 0.65f, 0.49f, 1.0f};
constexpr float kPanelAlpha = 0.94f;
constexpr const char* kSyncLabels[] = {
    "VRR + VSync", "固定刷新 / 允许撕裂", "固定刷新 + VSync", "固定刷新 / Fast Sync（模拟）",
};
constexpr const char* kStabilityLabels[] = {"理想恒定", "紧凑抖动", "宽尾抖动", "自定义"};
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
    {ConsoleTab::Waveform, "波形", "帧率与波形", "##waveform"},
    {ConsoleTab::Latency, "延迟", "同步与低延迟", "##latency"},
    {ConsoleTab::Scene, "场景", "场景与 OSLTT", "##scene"},
    {ConsoleTab::Score, "乐谱", "乐谱与录制", "##score"},
    {ConsoleTab::Blind, "盲测", "双盲实验", "##blind"},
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
    c[ImGuiCol_CheckMark] = c[ImGuiCol_SliderGrab] = c[ImGuiCol_PlotLines] = kAccent;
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
bool CommitNumber(const char* id, const char* label, T& value, T lo, T hi, const char* format) {
    Field(label);
    char text[64];
    std::snprintf(text, sizeof(text), format, value);
    constexpr auto numberChars = std::is_floating_point_v<T> ? ImGuiInputTextFlags_CharsScientific
                                                            : ImGuiInputTextFlags_CharsDecimal;
    // InputScalar does not support EnterReturnsTrue in 1.91.8. Keep the edit in
    // InputText until a complete value is committed so intermediate text cannot rebuild a profile.
    if (!ImGui::InputText(id, text, sizeof(text), numberChars | ImGuiInputTextFlags_EnterReturnsTrue |
                          ImGuiInputTextFlags_AutoSelectAll)) return false;
    const char* end = text + std::char_traits<char>::length(text);
    const char* begin = text + (text[0] == '+');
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

void WaveformSource(WaveformTabState& s, ConsoleActions& actions) {
    Section("波形来源");
    const auto& samples = core::kBuiltinCaptureSamples;
    {
        float labelWidth = 0.0f;
        for (size_t i = 0; i < core::kQuickBuiltinSampleCount; ++i) {
            labelWidth = std::max(labelWidth, ImGui::CalcTextSize(samples[i].label).x);
        }
        const float buttonWidth = labelWidth + 2.0f * ImGui::GetStyle().FramePadding.x + 1.0f;
        ButtonRow row(buttonWidth / ImGui::GetFontSize(), static_cast<int>(core::kQuickBuiltinSampleCount));
        for (size_t i = 0; i < core::kQuickBuiltinSampleCount; ++i) {
            if (row.Button(samples[i].label, s.sourceLabel == samples[i].label)) {
                actions.loadBuiltinSample = static_cast<int>(i);
            }
        }
    }
    {
        const char* preview = "选择内置样本…";
        for (const auto& sample : samples) {
            if (s.sourceLabel == sample.label) {
                preview = sample.label;
                break;
            }
        }
        Field("全部内置实测样本（16 份）");
        if (ImGui::BeginCombo("##allBuiltinSamples", preview)) {
            for (int i = 0; i < static_cast<int>(std::size(samples)); ++i) {
                const bool selected = (s.sourceLabel == samples[i].label);
                if (ImGui::Selectable(samples[i].label, selected)) actions.loadBuiltinSample = i;
                if (selected) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
    }
    if (s.sourceFrames > 0) ImGui::TextWrapped("%s · %zu 帧", s.sourceLabel.c_str(), s.sourceFrames);
    {
        ButtonRow row(9.4f, 2);
        ImGui::BeginDisabled(s.sourceFrames == 0);
        if (row.Button("原样 1:1 回放", s.rawReplay) && !s.rawReplay) actions.replayModeChanged = true;
        ImGui::EndDisabled();
        if (row.Button("保序映射至目标", !s.rawReplay) && s.rawReplay) actions.replayModeChanged = true;
    }
    if (s.sourceFrames == 0) Notice("原样回放需先导入采集。");
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##importPath", "CapFrameX / PresentMon 文件", s.importPath.data(), s.importPath.size());
    {
        ButtonRow row(8.0f);
        ImGui::BeginDisabled(s.importPath.front() == '\0');
        actions.importCapture = row.Button("导入采集");
        ImGui::EndDisabled();
        actions.generateAr = row.Button("生成 AR(1)");
    }
    Status(s.status);
}

void WaveformTab(WaveformTabState& s, ConsoleActions& actions) {
    const auto spacing = ImGui::GetStyle().ItemSpacing;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {spacing.x, spacing.y * 0.72f});
    ImGui::PushStyleVar(ImGuiStyleVar_SeparatorTextPadding, {0, 3});
    WaveformSource(s, actions);
    Section("波形预览");
    if (s.profile.empty()) {
        s.previewOffset = 0;
        Notice("暂无波形数据；请导入采集文件或生成 AR(1) 波形。");
    } else {
        const size_t count = std::min(size_t{400}, s.profile.size());
        const int maxOffset = static_cast<int>(std::min(s.profile.size() - count,
                                                        static_cast<size_t>(INT_MAX - 400)));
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
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
                ImGui::SetTooltip("拖动滑块，或按住 Ctrl 滚动预览。");
            }
        }
        ImGui::TextDisabled("第 %d–%zu 帧 / 共 %zu 帧", s.previewOffset + 1,
                            static_cast<size_t>(s.previewOffset) + count, s.profile.size());
        PlotMs("##preview", s.profile.subspan(static_cast<size_t>(s.previewOffset), count),
               4.5f * ImGui::GetFontSize());
    }

    Section("实时帧时间");
    PlotMs("##live", s.liveMs, 4.5f * ImGui::GetFontSize(), s.liveOffset, "等待实时帧时间样本");

    Section("波形统计");
    if (s.stats.count > 0) {
        const auto& f = s.stats;
        ImGui::TextWrapped("调和均值 %.2f FPS   %.3f ms / 帧", f.avgFps, f.avgMs);
        ImGui::TextWrapped("1%% High %.2f FPS   标准差 %.3f ms", f.high1Fps, f.stdDevMs);
        ImGui::TextDisabled("1%% Low 三种口径");
        ImGui::TextWrapped("P1  %.2f FPS", f.low1P1Fps);
        ImGui::TextWrapped("均值（FrameView） %.2f FPS", f.low1AverageFps);
        ImGui::TextWrapped("积分（Afterburner） %.2f FPS", f.low1IntegralFps);
        ImGui::TextWrapped("P01 / P50 / P99  %.3f / %.3f / %.3f ms", f.p01Ms, f.medianMs, f.p99Ms);
        ImGui::Text("ACF(1)  %.3f", f.acf1);
    } else {
        Notice("暂无可统计的波形样本");
    }
    Metric("功率谱相关系数 R", s.psdR, "");

    Section("预设与刷新率");
    const auto& e = s.envelope;
    ImGui::TextWrapped("显示器 %.2f Hz   估计触顶比例 %.2f%%", e.displayHz, 100.0 * e.estimatedCapHitRatio);
    if (e.willCapHit) {
        Notice(e.intentionalCapHit ? "本实验有意触及刷新上限。" : "快端超出刷新率安全余量。", kCapWarning);
    }
    if (s.stats.count > 0) {
        // Bound the scaled mean by the fastest actual sample, not the P99 or the current target.
        const double ceiling = 0.98 * e.displayHz * s.stats.avgFps / core::MsToFps(s.stats.minMs);
        ImGui::TextWrapped("无撞顶上限 %.1f FPS / 宽尾标准 %.1f FPS", ceiling, e.standardAvgFpsForHz);
    }
    if (s.rawReplay) Notice("当前为原样 1:1 回放，切换至「保序映射至目标」后可调节目标帧率。");
    ImGui::BeginDisabled(s.rawReplay);
    const char* const presets[] = {
        "理想恒定 · 300 / 300 / 300 FPS",
        "紧凑抖动 · 240 / 300 / 360 FPS",
        "宽尾抖动 · 150 / 300 / 450 FPS",
        "自定义",
    };
    if (EnumCombo("##preset", "稳定度预设（P1 / 平均 / 1% High）", s.preset, presets) &&
        s.preset != core::StabilityPreset::Custom) {
        const auto p = core::StabilityProfile::FromPreset(s.preset);
        s.options.targetLow1Fps = p.low1Fps;
        s.options.targetAvgFps = p.targetAvgFps;
        s.options.targetHigh1Fps = p.high1Fps;
        s.options.minFrametimeMs = std::min(s.options.minFrametimeMs, core::FpsToMs(p.high1Fps));
        s.options.maxFrametimeMs = std::max(s.options.maxFrametimeMs, core::FpsToMs(p.low1Fps));
        s.previewOffset = 0;
        actions.profileChanged = true;
    }
    {
        const int hz[] = {240, 360, 480, 540};
        const char* const labels[] = {"缩放至 240 Hz", "缩放至 360 Hz", "缩放至 480 Hz", "缩放至 540 Hz"};
        ButtonRow row(6.7f, IM_ARRAYSIZE(labels));
        for (int i = 0; i < IM_ARRAYSIZE(labels); ++i) {
            if (row.Button(labels[i])) {
                actions.scaleForHz = hz[i];
                s.previewOffset = 0;
            }
        }
    }

    ImGui::EndDisabled();

    if (ImGui::CollapsingHeader("高级波形参数")) {
        ImGui::BeginDisabled(s.rawReplay);
        Notice("数值输入按 Enter 应用。P1 ≤ 平均 ≤ 1% High。");
        auto& o = s.options;
        const double minFps = core::MsToFps(o.maxFrametimeMs);
        const double maxFps = core::MsToFps(o.minFrametimeMs);
        bool editedTargets = NumberField("##p1", "1% Low（P1，FPS）", o.targetLow1Fps,
                                         std::min(minFps, o.targetAvgFps), o.targetAvgFps);
        editedTargets |= NumberField("##avg", "平均（FPS）", o.targetAvgFps,
                                     o.targetLow1Fps, o.targetHigh1Fps);
        editedTargets |= NumberField("##high1", "1% High（FPS）", o.targetHigh1Fps,
                                     o.targetAvgFps, std::max(maxFps, o.targetAvgFps));
        if (editedTargets) s.preset = core::StabilityPreset::Custom;
        bool edited = editedTargets;
        edited |= NumberField("##minMs", "帧时间下限（ms）", o.minFrametimeMs,
                              0.1, core::FpsToMs(o.targetHigh1Fps), "%.3f");
        edited |= NumberField("##maxMs", "帧时间上限（ms）", o.maxFrametimeMs,
                              core::FpsToMs(o.targetLow1Fps), 1000.0, "%.3f");
        constexpr int windows[] = {0, 101, 501, 1001};
        int window = static_cast<int>(std::lower_bound(std::begin(windows), std::end(windows) - 1,
                                                       o.detrendWindow) - std::begin(windows));
        const char* const windowLabels[] = {"关闭", "101 帧", "501 帧", "1001 帧"};
        Field("滑动中值去趋势窗口");
        if (ImGui::SliderInt("##detrend", &window, 0, IM_ARRAYSIZE(windows) - 1,
                             windowLabels[window], kNoInput)) {
            o.detrendWindow = windows[window];
            edited = true;
        }
        edited |= ImGui::Checkbox("慢端软限幅（P99）", &o.winsorizeUpper);
        edited |= ImGui::Checkbox("快端软限幅（P01）", &o.winsorizeLower);
        edited |= NumberField("##rho", "AR(1) 相关系数", o.ar1Rho, -0.99, 0.99);
        edited |= CommitNumber("##seed", "AR(1) 随机种子", o.syntheticSeed, uint32_t{0},
                               (std::numeric_limits<uint32_t>::max)(), "%u");
        actions.profileChanged |= edited;
        ImGui::EndDisabled();
    }
    if (ImGui::CollapsingHeader("负载与卡顿注入", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (s.rawReplay) Notice("原样回放使用 CPU 步调，不叠加负载或卡顿。");
        ImGui::BeginDisabled(s.rawReplay);
        if (ImGui::RadioButton("CPU 步调主导", s.rawReplay || !s.gpuBound)) s.gpuBound = false;
        if (ImGui::RadioButton("GPU 满载主导", !s.rawReplay && s.gpuBound)) s.gpuBound = true;
        if (!s.rawReplay && s.gpuBound) Notice("由 GPU 负载控制节拍，旁路 CPU 等待。");
        ImGui::BeginDisabled(!s.gpuBound);
        DoubleSlider("##gpuTarget", "目标 GPU 负载", s.gpuTargetMs, 0.5, 12.0, "%.2f ms");
        ImGui::EndDisabled();
        ImGui::Checkbox("偏航扇区平滑降帧（20°–65°）", &s.yawSector);
        ImGui::BeginDisabled(!s.yawSector);
        DoubleSlider("##fpsDrop", "扇区 FPS 降幅比例", s.fpsDropRatio, 0.0, 0.9, "%.2f");
        ImGui::EndDisabled();
        ImGui::TextUnformatted("立即注入卡顿");
        ButtonRow hitches(8.5f);
        if (hitches.Button("12 ms")) actions.hitchMs = 12.0;
        if (hitches.Button("20 ms")) actions.hitchMs = 20.0;
        if (hitches.Button("33 ms")) actions.hitchMs = 33.0;
        if (hitches.Button("3 帧微卡顿簇")) {
            actions.hitchMs = 4.0;
            actions.hitchFrames = 3;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("连续 3 帧，每帧增加 4 ms。");
        ImGui::EndDisabled();
    }
    ImGui::PopStyleVar(2);
}

void LatencyTab(LatencyTabState& s) {
    Section("同步与节拍");
    EnumCombo("##sync", "显示同步方式", s.sync, kSyncLabels);
    Notice("窗口/驱动切换 VRR 需配合显卡控制面板设置。");
    const char* const pacing[] = {"相位锁定", "相对间隔"};
    EnumCombo("##pacing", "CPU 定时方式", s.pacing, pacing);
    ImGui::Text("校准唤醒余量  %.3f ms", s.wakeMarginMs);

    Section("低延迟后端");
    const auto& t = s.telemetry;
    const bool nvidia = t.vendor == latency::LowLatencyVendor::NvidiaReflex;
    const char* vendor = nvidia ? "NVIDIA Reflex" :
        t.vendor == latency::LowLatencyVendor::AmdAntiLag2 ? "AMD Anti-Lag 2" : "无";
    ImGui::Text("厂商后端  %s", vendor);
    Notice(t.supported ? "设备与驱动支持" : "当前设备或驱动不可用", t.supported ? kAccent : kWarning);
    const char* const modes[] = {"关闭", "开启", "开启 + Boost"};
    Field("请求模式");
    const int mode = static_cast<int>(s.mode);
    ImGui::BeginDisabled(!t.supported);
    if (ImGui::BeginCombo("##mode", modes[mode])) {
        for (int i = 0; i < 3; ++i) {
            ImGui::BeginDisabled(i == 2 && !nvidia);
            if (ImGui::Selectable(modes[i], i == mode)) s.mode = static_cast<latency::LowLatencyMode>(i);
            if (i == mode) ImGui::SetItemDefaultFocus();
            ImGui::EndDisabled();
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    ImGui::Text("实际模式  %s", modes[static_cast<int>(t.mode)]);
    ImGui::Text("App_Called_Sleep 次数  %llu", static_cast<unsigned long long>(t.calledSleepCount));
    ImGui::Text("闪光标记  %llu", static_cast<unsigned long long>(t.flashMarkerCount));
    ImGui::Text("完整标记帧  %llu", static_cast<unsigned long long>(t.completedMarkerFrames));
    ImGui::TextColored(t.pairingViolationCount ? kWarning : kSubtle, "标记配对违规  %llu",
                       static_cast<unsigned long long>(t.pairingViolationCount));
    Status(s.status);

    Section("PC 延迟 · PCL");
    if (t.pclSamplesAvailable) {
        ImGui::Text("最近 %.3f / 均值 %.3f ms", t.lastPcLatencyMs, t.meanPcLatencyMs);
        ImGui::Text("P99  %.3f ms", t.p99PcLatencyMs);
        PlotMs("##pcl", std::span<const double>(t.recentPcLatencyMs), 5.4f * ImGui::GetFontSize());
    } else {
        Notice("暂无 PCL 测量数据");
    }

    Section("Reflex 自动限帧公式估算");
    Notice("H 为显示器刷新率；此处为公式估算，并非驱动实测值。");
    if (std::isfinite(s.cap.refreshHz) && s.cap.refreshHz > 0.0) {
        ImGui::Text("H = %.2f Hz", s.cap.refreshHz);
        const auto formula = [](const char* label, double fps, double margin) {
            ImGui::TextUnformatted(label);
            if (std::isfinite(fps) && fps > 0.0 && std::isfinite(margin)) {
                ImGui::Text("%.3f FPS   余量 +%.3f ms", fps, margin);
            } else {
                Notice("不可用");
            }
        };
        formula("H - H² / 3600", s.cap.formula3600Fps, s.cap.margin3600Ms);
        formula("H - H² / 4096", s.cap.formula4096Fps, s.cap.margin4096Ms);
        Notice("帧时间余量 = 1000 / 限帧值 - 1000 / H");
    } else {
        Notice("刷新率不可用，无法估算。");
    }
}

void SceneTab(OsLttTabState& s, DisplayProjectionState& projection, TargetLockState& targetLock,
              FlickDemoState& flick, ConsoleActions& actions, int viewportWidth) {
    Section("靶场照明");
    const char* const lighting[] = {"中性明亮主场景", "暗部压力子场景"};
    EnumCombo("##lighting", "照明预设", s.lighting, lighting);

    Section("画面与 FOV（CS2）");
    DoubleSlider("##cs2Fov", "CS2 FOV（4:3 基准）", projection.cs2FovDeg, core::kCs2MinFovDeg, core::kCs2MaxFovDeg,
                 "%.1f°");
    Field("画面比例（锁定垂直 FOV，原生 16:9）");
    {
        ButtonRow aspectRow(4.2f, core::kAspectRatioPresetCount);
        for (int i = 0; i < core::kAspectRatioPresetCount; ++i) {
            const auto presetId = core::kAspectRatios[i].id;
            if (aspectRow.Button(core::kAspectRatios[i].shortLabel, projection.aspect == presetId)) {
                projection.aspect = presetId;
            }
        }
        const double displayAspect = projection.viewportHeight > 0
            ? static_cast<double>(projection.viewportWidth) / static_cast<double>(projection.viewportHeight)
            : core::kNativeMonitorAspect;
        const auto info = core::ComputeCs2ProjectionInfo(projection.cs2FovDeg, projection.aspect, displayAspect);
        ImGui::TextWrapped("垂直 FOV %.2f°（锁定） · 水平 FOV %.2f° · 当前拉伸 %.2f×", info.verticalFovDeg,
                           info.horizontalFovDeg, info.horizontalStretch);
    }

    Section("移动靶视角锁定");
    ImGui::Checkbox("视角锁定跟随移动靶中心点（快捷键 L）", &targetLock.enabled);
    {
        int index = static_cast<int>(targetLock.target);
        index = std::clamp(index, 0, core::kVisibleMovingTargetCount - 1);
        const char* labels[core::kVisibleMovingTargetCount] = {core::kMovingTargets[0].label,
                                                              core::kMovingTargets[1].label};
        Field("锁定目标");
        if (ImGui::BeginCombo("##targetLockTarget", labels[index])) {
            for (int i = 0; i < core::kVisibleMovingTargetCount; ++i) {
                if (ImGui::Selectable(labels[i], index == i)) index = i;
            }
            ImGui::EndCombo();
        }
        targetLock.target = static_cast<core::MovingTargetId>(index);
    }
    DoubleSlider("##targetSpeed", "移动靶速度倍率", targetLock.speedScale, 0.25, 4.0, "%.2fx");
    if (targetLock.enabled) {
        ImGui::TextWrapped("目标 X %.2f m · Yaw %.2f° · Pitch %.2f°", targetLock.liveTargetX, targetLock.liveYawDeg,
                           targetLock.livePitchDeg);
        Notice("锁定期间准星始终对准靶心；可用 WASD 平移观察视差。");
    }

    Section("固定靶一次定位演示");
    {
        int index = static_cast<int>(flick.target);
        index = std::clamp(index, 0, core::kVisibleMovingTargetCount - 1);
        const char* labels[core::kVisibleMovingTargetCount] = {core::kStaticTargets[0].label,
                                                              core::kStaticTargets[1].label};
        Field("目标固定靶");
        if (ImGui::BeginCombo("##flickTarget", labels[index])) {
            for (int i = 0; i < core::kVisibleMovingTargetCount; ++i) {
                if (ImGui::Selectable(labels[i], index == i)) index = i;
            }
            ImGui::EndCombo();
        }
        flick.target = static_cast<core::MovingTargetId>(index);
    }
    DoubleSlider("##flickDuration", "一次定位时间（s）", flick.durationSec, 0.10, 3.00, "%.2f s");
    DoubleSlider("##flickAccel", "加速倍率", flick.accelWeight, 0.25, 10.0, "%.2f×");
    DoubleSlider("##flickDecel", "减速倍率", flick.decelWeight, 0.25, 10.0, "%.2f×");
    ImGui::Checkbox("循环播放（复位、定位、停顿）", &flick.loop);
    {
        const auto k = core::ComputeFlickKinematics(
            {flick.target, flick.durationSec, flick.accelWeight, flick.decelWeight, 0.5, 1.0});
        ImGui::TextWrapped("位移 %.2f°（Yaw %.2f° / Pitch %.2f°） · 峰值 %.1f°/s", k.totalAngleDeg, k.targetYawDeg,
                           k.targetPitchDeg, k.peakSpeedDegPerSec);
        ImGui::TextWrapped("加速 %.0f°/s²（%.0f ms） / 减速 %.0f°/s²（%.0f ms） · 比例 %.2f:1", k.accelDegPerSec2,
                           k.accelTimeSec * 1000.0, k.decelDegPerSec2, k.decelTimeSec * 1000.0,
                           flick.accelWeight / std::max(flick.decelWeight, 1e-4));
    }
    Notice("加/减速倍率控制两段加速度比值，总移动时间严格按设定值执行。");
    {
        ButtonRow flickRow(9.0f, 2);
        actions.triggerFlick = flickRow.Button(flick.running ? "重新触发定位（K）" : "触发一次定位（K）");
        actions.stopFlick = flickRow.Button("停止并复位");
    }
    Status(flick.status);

    if (ImGui::CollapsingHeader("OSLTT 光敏触发")) {
        ImGui::Checkbox("启用闪光与准星叠层", &s.flash.enabled);
        ImGui::BeginDisabled(!s.flash.enabled);
        actions.flash = ImGui::Button("手动触发闪光测试", {-FLT_MIN, 0});
        Notice("使用光敏探头测量时，请勿让控制台覆盖闪光块。");
        auto& f = s.flash;
        const int width = std::max(viewportWidth, 1);
        const int height = std::max(s.viewportHeight, 1);
        ImGui::Checkbox("绘制准星", &f.drawCrosshair);
        if (ImGui::CollapsingHeader("闪光块与准星设置")) {
            Notice("数值输入按 Enter 应用，坐标以画面左上角为原点。");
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
        }
        ImGui::EndDisabled();
    }

    Section("PresentMon 采集与导出");
    ImGui::BeginDisabled(s.captureRunning);
    actions.capture = ImGui::Button(s.captureRunning ? "采集中…" : "启动 5 秒后台采集", {-FLT_MIN, 0});
    ImGui::EndDisabled();
    if (!s.captureRunning && !s.captureAvailable) Notice("暂无可用采集报告。");
    Metric("Independent Flip 占比", s.independentFlipRatio, "%", 100.0);
    Metric("显示间隔标准差", s.displayStdDevMs, "ms");
    Metric("动画总误差", s.animationErrorMs, "ms");
    Metric("平均等待显示", s.untilDisplayedMs, "ms");
    ImGui::BeginDisabled(!s.captureAvailable || s.captureRunning);
    ButtonRow exports(8.0f);
    actions.exportCsv = exports.Button("导出汇总 CSV");
    actions.exportJson = exports.Button("导出汇总 JSON");
    ImGui::EndDisabled();
    Status(s.status);
}

void ScoreTab(ScoreTabState& s, ConsoleActions& actions, bool targetLockEnabled, bool flickRunning) {
    Section("输入乐谱回放");
    if (targetLockEnabled) {
        Notice("当前处于「移动靶视角锁定」（按 L 退出）；开始回放或录制将自动退出锁定。");
    }
    if (flickRunning) {
        Notice("当前正在执行「固定靶一次定位演示」（按 K 停止）；开始回放或录制将自动停止定位。");
    }
    const char* const builtins[] = {
        "Score01_SteadyTrack", "Score02_EntryClear",
        "Score03_StrafeMirror", "Score04_LoadSectorSweep",
    };
    Field("内建动作乐谱");
    actions.selectScore = ImGui::Combo("##builtins", &s.builtin, builtins, IM_ARRAYSIZE(builtins));
    const char* const descriptions[] = {"跟枪", "急停甩枪", "横移锁头", "负载扇区横扫"};
    Notice(descriptions[s.builtin]);
    if (ImGui::Button("载入选中的内建乐谱", {-FLT_MIN, 0})) actions.selectScore = true;
    const char* const modes[] = {"平滑样条", "原始离散计数"};
    EnumCombo("##playMode", "回放采样方式", s.mode, modes);
    Field("虚拟降采样率");
    const char* const rates[] = {"原始采样（关闭）", "125 Hz", "250 Hz", "500 Hz", "1000 Hz"};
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
    ImGui::Checkbox("自由瞄准（鼠标与 WASD）", &s.freeAim);
    {
        ButtonRow row(10.0f);
        ImGui::BeginDisabled(s.recording);
        actions.playScore = row.Button("倒计时 1.0 s 回放");
        ImGui::EndDisabled();
        actions.stopScore = row.Button("停止并复位");
    }

    Section("鼠标参数与录制");
    Notice("数值输入按 Enter 应用；逐帧记录鼠标计数与 WASD。");
    ImGui::BeginDisabled(s.recording);
    IntegerField("##dpi", "鼠标 DPI", s.dpi, 1, 100000);
    NumberField("##sens", "游戏灵敏度", s.sensitivity, 0.001, 100.0, "%.3f");
    ImGui::EndDisabled();
    if (!s.recording) actions.recordScore = ImGui::Button("开始录制", {-FLT_MIN, 0});
    Field(".vrrscore 文件路径（UTF-8）");
    ImGui::InputText("##scorePath", s.path.data(), s.path.size());
    ButtonRow files(8.0f);
    ImGui::BeginDisabled(s.path.front() == '\0');
    actions.saveScore = files.Button(s.recording ? "停止并保存" : "保存乐谱");
    ImGui::EndDisabled();
    if (s.recording) actions.recordScore = files.Button("停止录制");
    else {
        ImGui::BeginDisabled(s.path.front() == '\0');
        actions.loadScore = files.Button("载入文件");
        ImGui::EndDisabled();
    }
    Status(s.status);
}

bool BlindInProgress(core::BlindPhase phase) {
    return phase != core::BlindPhase::Idle && phase != core::BlindPhase::Complete;
}

void BlindTab(BlindTabState& s, ConsoleActions& actions, std::span<const core::ExperimentPreset> presets,
              const TargetLockState& targetLock, const FlickDemoState& flick, const DisplayProjectionState& projection) {
    if (BlindInProgress(s.phase)) return;
    Section("试验设置");
    {
        const char* const viewModes[] = {"内建乐谱横扫（默认）", "锁定移动靶中心点", "固定靶一次定位"};
        int viewIndex = static_cast<int>(s.cameraMode);
        viewIndex = std::clamp(viewIndex, 0, static_cast<int>(std::size(viewModes)) - 1);
        Field("盲测视角模式");
        if (ImGui::Combo("##blindViewMode", &viewIndex, viewModes, IM_ARRAYSIZE(viewModes))) {
            s.cameraMode = static_cast<core::BlindCameraMode>(viewIndex);
        }
        const auto& aspect = core::GetAspectRatioDesc(projection.aspect);
        const char* modeText = "内建乐谱横扫";
        if (s.cameraMode == core::BlindCameraMode::TargetLock) {
            modeText = "锁定移动靶中心点";
        } else if (s.cameraMode == core::BlindCameraMode::SingleFlick) {
            modeText = "固定靶一次定位";
        }
        if (s.cameraMode == core::BlindCameraMode::TargetLock) {
            ImGui::TextWrapped("视角：%s · 锁定 %s · %.2fx 速度 · CS2 FOV %.1f° · 比例 %s",
                               modeText, core::GetMovingTargetDesc(targetLock.target).label, targetLock.speedScale,
                               projection.cs2FovDeg, aspect.cliName);
        } else if (s.cameraMode == core::BlindCameraMode::SingleFlick) {
            ImGui::TextWrapped("视角：%s · 目标 %s · %.2f s · 加/减 %.2f:%.2f · CS2 FOV %.1f° · 比例 %s",
                               modeText, core::GetStaticTargetDesc(flick.target).label, flick.durationSec,
                               flick.accelWeight, flick.decelWeight, projection.cs2FovDeg, aspect.cliName);
        } else {
            ImGui::TextWrapped("视角：%s · CS2 FOV %.1f° · 比例 %s", modeText, projection.cs2FovDeg, aspect.cliName);
        }
    }
    const char* const protocols[] = {"2AFC · 双选偏好", "ABX · 匹配辨别"};
    EnumCombo("##protocol", "试验协议", s.protocol, protocols);
    const char* const rounds[] = {"24 轮", "30 轮"};
    int roundIndex = s.totalRounds == 30 ? 1 : 0;
    Field("试验轮数");
    if (ImGui::Combo("##rounds", &roundIndex, rounds, IM_ARRAYSIZE(rounds))) {
        s.totalRounds = roundIndex == 1 ? 30 : 24;
    }
    ImGui::TextUnformatted("实验预设");
    {
        const char* const names[] = {"Exp-1", "Exp-2", "Exp-3", "Exp-4", "Exp-5"};
        ButtonRow row(4.5f, IM_ARRAYSIZE(names));
        for (int i = 0; i < IM_ARRAYSIZE(names); ++i) {
            if (row.Button(names[i], s.preset == i)) s.preset = i;
        }
    }
    const bool hasSource = !s.importedSourceName.empty();
    ImGui::BeginDisabled(!hasSource);
    ImGui::Checkbox("使用当前已导入波形", &s.useImportedWaveform);
    ImGui::EndDisabled();
    if (!hasSource) Notice("未导入外部波形");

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
    Notice("含约 20% 对照轮。播放阶段隐藏控制台，每轮结束后作答。");
    actions.startBlind = ImGui::Button("开始正式盲测", {-FLT_MIN, 0});
    Status(s.status);

    Section("试验统计");
    if (s.result) {
        const auto& result = *s.result;
        ImGui::Text("已完成  %d / %d 轮", s.completedRounds, result.totalTrials);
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
        if (s.regression) {
            const auto& fit = *s.regression;
            ImGui::Text("线性回归  斜率 %.4g / 截距 %.4g", fit.slope, fit.intercept);
            ImGui::Text("r = %.4f   R² = %.4f", fit.r, fit.rSquared);
        } else {
            Notice("线性回归不可用：待采集动画误差关联数据。");
        }
        ButtonRow exports(8.0f);
        actions.exportBlindCsv = exports.Button("导出盲测 CSV");
        actions.exportBlindJson = exports.Button("导出盲测 JSON");
    } else {
        Notice("完成试验后显示统计；作答期间不显示结果。");
    }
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

bool ButtonRelease(UINT message) {
    return message == WM_LBUTTONUP || message == WM_RBUTTONUP ||
           message == WM_MBUTTONUP || message == WM_XBUTTONUP;
}

} // namespace

struct DebugConsoleUI::Impl {
    enum class Input { Hidden, Normal, Vote };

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
    const bool hidden = impl_->input == Impl::Input::Hidden;
    // Do not feed queued character, key, move, or wheel events while no frame will consume them.
    // Still release backend-owned mouse capture and maintain Win32 focus / tracking bookkeeping.
    if (hidden && !ButtonRelease(message) && message != WM_MOUSELEAVE && message != WM_NCMOUSELEAVE &&
        message != WM_KILLFOCUS && message != WM_SETFOCUS && message != WM_INPUTLANGCHANGE) return 0;
    CurrentContext current(impl_->imgui);
    const auto handled = ImGui_ImplWin32_WndProcHandler(hwnd, message, wParam, lParam);
    if (hidden) ImGui::GetIO().ClearEventsQueue();
    return hidden ? 0 : handled;
}

ConsoleActions DebugConsoleUI::Build(ConsoleState& state, bool voteOnly) {
    ConsoleActions actions;
    if (!impl_) return actions;
    if ((voteOnly && state.blind.phase != core::BlindPhase::AwaitResponse) ||
        (!voteOnly && BlindInProgress(state.blind.phase))) {
        SkipFrame();
        return actions;
    }
    auto& ui = *impl_;
    ui.drawReady = ui.wantsMouse = ui.wantsKeyboard = false;
    CurrentContext current(ui.imgui);
    auto& io = ImGui::GetIO();
    const auto mode = voteOnly ? Impl::Input::Vote : Impl::Input::Normal;
    const bool changedMode = mode != ui.input;
    if (changedMode) {
        io.ClearEventsQueue();
        io.ClearInputKeys();
        io.ClearInputMouse();
        io.SetAppAcceptingEvents(true);
        // Tab and Space are application shortcuts outside a vote. Do not let
        // global ImGui keyboard navigation claim them in the regular console.
        if (voteOnly) io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        else io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
        ui.input = mode;
    }
    ImGui_ImplDX12_NewFrame();
    ImGui_ImplWin32_NewFrame();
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

    if (voteOnly) {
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
            ImGui::TextColored(kAccent, "VRR 实验台");
            ImGui::Spacing();

            const float available = ImGui::GetContentRegionAvail().x;
            const auto& style = ImGui::GetStyle();
            const float gap = style.ItemSpacing.x;
            const float tabWidth = ImGui::CalcTextSize("波形").x + 2.0f * style.FramePadding.x;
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
                if (pressed) ui.tab = tab.id;
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", tab.title);
            }
            for (const TabInfo& tab : kTabs) if (tab.id == ui.tab) active = &tab;
            ImGui::Spacing();
            if (ui.resetScroll) {
                ImGui::SetNextWindowScroll({-1.0f, 0.0f});
                ui.resetScroll = false;
            }
            if (ImGui::BeginChild(active->scrollId, {0, 0})) {
                ImGui::TextUnformatted(active->title);
                switch (ui.tab) {
                case ConsoleTab::Waveform: WaveformTab(state.wave, actions); break;
                case ConsoleTab::Latency: LatencyTab(state.latency); break;
                case ConsoleTab::Scene:
                    SceneTab(state.osltt, state.projection, state.targetLock, state.flick, actions,
                             static_cast<int>(ui.dx->GetWidth()));
                    break;
                case ConsoleTab::Score:
                    ScoreTab(state.score, actions, state.targetLock.enabled, state.flick.running);
                    break;
                case ConsoleTab::Blind:
                    BlindTab(state.blind, actions, ui.blindPresets, state.targetLock, state.flick,
                             state.projection);
                    break;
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
    ui.input = Impl::Input::Hidden;
    CurrentContext current(ui.imgui);
    auto& io = ImGui::GetIO();
    io.SetAppAcceptingEvents(false);
    io.ClearEventsQueue();
    io.ClearInputKeys();
    io.ClearInputMouse();
}

} // namespace vrr::ui
