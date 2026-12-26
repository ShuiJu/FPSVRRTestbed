#include "vrr/app/Win32Window.hpp"

#include <algorithm>
#include <cstring>

namespace vrr::app {

Win32Window::Win32Window() = default;
Win32Window::~Win32Window() { Destroy(); }

bool Win32Window::Create(const std::wstring& title, int x, int y, int width, int height,
                         std::string* outError, bool visible) {
    Destroy();
    width_ = width;
    height_ = height;

    HINSTANCE hinst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &Win32Window::WndProcThunk;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"FpsVrrTestbedWindowClass";
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        if (outError) *outError = "RegisterClassExW failed";
        return false;
    }

    const DWORD exStyle = visible ? WS_EX_APPWINDOW : (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
    const DWORD style = visible ? (WS_POPUP | WS_VISIBLE) : WS_POPUP;
    hwnd_ = CreateWindowExW(exStyle, wc.lpszClassName, title.c_str(), style, x, y, width, height,
                            nullptr, nullptr, hinst, this);
    if (!hwnd_) {
        if (outError) *outError = "CreateWindowExW failed";
        return false;
    }
    visible_ = visible;
    if (visible_) {
        ShowWindow(hwnd_, SW_SHOW);
        UpdateWindow(hwnd_);
    }
    return true;
}

void Win32Window::Destroy() {
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    visible_ = false;
    cursorHidden_ = false;
}

bool Win32Window::ProcessMessages() {
    ClearKeyEdges();
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) quitRequested_ = true;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return !quitRequested_;
}

void Win32Window::ClearKeyEdges() {
    std::memset(keyPressedEdge_, 0, sizeof(keyPressedEdge_));
    leftUiClick_ = false;
}

void Win32Window::SetClientCursorHidden(bool hidden) {
    if (!visible_ || cursorHidden_ == hidden) return;
    cursorHidden_ = hidden;
    POINT mouse{};
    if (GetCursorPos(&mouse) && WindowFromPoint(mouse) == hwnd_) {
        SetCursor(hidden ? nullptr : LoadCursorW(nullptr, IDC_ARROW));
    }
}

bool Win32Window::WasKeyPressed(int vk) const {
    if (vk < 0 || vk > 255) return false;
    return keyPressedEdge_[vk];
}

LRESULT CALLBACK Win32Window::WndProcThunk(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    Win32Window* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<Win32Window*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<Win32Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->WndProc(hwnd, msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT Win32Window::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    const LRESULT handled = externalHook_ ? externalHook_(hwnd, msg, wParam, lParam) : 0;
    switch (msg) {
    case WM_CLOSE:
        quitRequested_ = true;
        return 0;
    case WM_DESTROY:
        quitRequested_ = true;
        PostQuitMessage(0);
        return 0;
    case WM_KEYDOWN:
        if (wParam < 256) {
            if (!keyDown_[wParam]) {
                keyPressedEdge_[wParam] = true;
                if (wParam == VK_ESCAPE && !handled) quitRequested_ = true;
            }
            keyDown_[wParam] = true;
        }
        return 0;
    case WM_KEYUP:
        if (wParam < 256) keyDown_[wParam] = false;
        return 0;
    case WM_LBUTTONDOWN:
        leftUiClick_ = true; // UI navigation only; never supplied to PacketQpc.
        break;
    case WM_SETCURSOR:
        if (cursorHidden_ && LOWORD(lParam) == HTCLIENT) {
            SetCursor(nullptr);
            return TRUE;
        }
        break;
    case WM_KILLFOCUS:
        std::memset(keyDown_, 0, sizeof(keyDown_));
        ClearKeyEdges();
        break;
    default:
        break;
    }
    return handled ? handled : DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace vrr::app
