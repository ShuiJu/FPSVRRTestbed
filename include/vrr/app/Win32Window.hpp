#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace vrr::app {

struct RawInputSnapshot {
    int32_t dx = 0;
    int32_t dy = 0;
    bool leftButtonClicked = false;
    int leftButtonClickCount = 0;
    int requestCount = 0; // number of WM_INPUT messages drained
};

class Win32Window {
public:
    Win32Window();
    ~Win32Window();

    Win32Window(const Win32Window&) = delete;
    Win32Window& operator=(const Win32Window&) = delete;

    bool Create(const std::wstring& title, int x, int y, int width, int height, std::string* outError = nullptr);
    void Destroy();

    HWND GetHwnd() const { return hwnd_; }
    int GetWidth() const { return width_; }
    int GetHeight() const { return height_; }

    bool ProcessMessages();
    void DrainRawInput(RawInputSnapshot& out);
    bool WasKeyPressed(int vk) const;
    void ClearKeyEdges();
    void RequestQuit() { quitRequested_ = true; }
    bool ShouldQuit() const { return quitRequested_; }

    bool IsRawInputRegistered() const { return rawInputRegistered_; }

private:
    static LRESULT CALLBACK WndProcThunk(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    void RegisterRawInput();

    HWND hwnd_ = nullptr;
    int width_ = 0;
    int height_ = 0;
    bool quitRequested_ = false;
    bool rawInputRegistered_ = false;
    std::vector<uint64_t> rawInputBuffer_;
    bool keyDown_[256] = {};
    bool keyPressedEdge_[256] = {};
};

} // namespace vrr::app
