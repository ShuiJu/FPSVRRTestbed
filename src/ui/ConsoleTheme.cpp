#include "ConsoleWidgets.hpp"

#include <filesystem>
#include <fstream>
#include <limits>
#include <windows.h>

namespace vrr::ui::detail {

namespace {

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

} // namespace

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

} // namespace vrr::ui::detail
