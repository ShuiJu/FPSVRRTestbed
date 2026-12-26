#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "vrr/app/InputRouter.hpp"

#include <cstdint>
#include <span>
#include <vector>
#include <functional>
#include <string>
#include <utility>

namespace vrr::app {

class Win32Window {
public:
    Win32Window();
    ~Win32Window();

    Win32Window(const Win32Window&) = delete;
    Win32Window& operator=(const Win32Window&) = delete;

    bool Create(const std::wstring& title, int x, int y, int width, int height,
                std::string* outError = nullptr, bool visible = true);
    void Destroy();

    HWND GetHwnd() const { return hwnd_; }
    int GetWidth() const { return width_; }
    int GetHeight() const { return height_; }

    bool ProcessMessages();
    bool WasKeyPressed(int vk) const;
    void ClearKeyEdges();
    struct KeyMessage { KeyEdge edge; UINT message; WPARAM vk; LPARAM data; };
    std::span<const KeyMessage> KeyMessages() const { return keyMessages_; }
    void SetDeferredNavigation(bool deferred) { deferredNavigation_ = deferred; }

    using WndProcHook = std::function<LRESULT(HWND, UINT, WPARAM, LPARAM)>;
    void SetExternalWndProcHook(WndProcHook hook) { externalHook_ = std::move(hook); }
    void SetClientCursorHidden(bool hidden);
    void RequestQuit() { quitRequested_ = true; }
    bool ShouldQuit() const { return quitRequested_; }


private:
    static LRESULT CALLBACK WndProcThunk(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND hwnd_ = nullptr;
    int width_ = 0;
    int height_ = 0;
    bool quitRequested_ = false;
    bool visible_ = false;
    bool cursorHidden_ = false;
    WndProcHook externalHook_;
    uint64_t nextSeq_ = 0;
    std::vector<KeyMessage> keyMessages_;
    bool deferredNavigation_ = false;
    bool keyDown_[256] = {};
    bool keyPressedEdge_[256] = {};
};

} // namespace vrr::app
