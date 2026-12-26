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
        RegisterRawInput();
    }
    return true;
}

void Win32Window::Destroy() {
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    rawInputRegistered_ = false;
    visible_ = false;
    cursorHidden_ = false;
}

void Win32Window::RegisterRawInput() {
    RAWINPUTDEVICE rid{};
    rid.usUsagePage = 0x01;
    rid.usUsage = 0x02;
    rid.dwFlags = 0;
    rid.hwndTarget = hwnd_;
    rawInputRegistered_ = RegisterRawInputDevices(&rid, 1, sizeof(rid)) == TRUE;
}

bool Win32Window::ProcessMessages() {
    ClearKeyEdges();
    MSG msg{};
    // Leave WM_INPUT in the queue for the buffered read after the latency sleep.
    while (PeekMessageW(&msg, nullptr, 0, WM_INPUT - 1, PM_REMOVE) ||
           PeekMessageW(&msg, nullptr, WM_INPUT + 1, 0xffff, PM_REMOVE)) {
        if (msg.message == WM_QUIT) quitRequested_ = true;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return !quitRequested_;
}

void Win32Window::ClearKeyEdges() { std::memset(keyPressedEdge_, 0, sizeof(keyPressedEdge_)); }

void Win32Window::SetClientCursorHidden(bool hidden) {
    if (!visible_ || cursorHidden_ == hidden) return;
    cursorHidden_ = hidden;
    POINT mouse{};
    if (GetCursorPos(&mouse) && WindowFromPoint(mouse) == hwnd_) {
        SetCursor(hidden ? nullptr : LoadCursorW(nullptr, IDC_ARROW));
    }
}

void Win32Window::DrainRawInput(RawInputSnapshot& out) {
    out = RawInputSnapshot{};
    if (!rawInputRegistered_) return;

    // Keep an aligned, reusable buffer and grow only if a packet cannot fit.
    if (rawInputBuffer_.empty()) rawInputBuffer_.resize(512);
    for (;;) {
        UINT bytes = static_cast<UINT>(rawInputBuffer_.size() * sizeof(uint64_t));
        auto* packets = reinterpret_cast<PRAWINPUT>(rawInputBuffer_.data());
        const UINT count = GetRawInputBuffer(packets, &bytes, sizeof(RAWINPUTHEADER));
        if (count == 0) break;
        if (count == static_cast<UINT>(-1)) {
            if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) break;
            rawInputBuffer_.resize(std::max(rawInputBuffer_.size() * 2,
                                            (bytes + sizeof(uint64_t) - 1) / sizeof(uint64_t)));
            continue;
        }
        out.requestCount += static_cast<int>(count);

        auto* ri = packets;
        for (UINT i = 0; i < count; ++i) {
            if (ri->header.dwType == RIM_TYPEMOUSE) {
                const RAWMOUSE& m = ri->data.mouse;
                if (!(m.usFlags & MOUSE_MOVE_ABSOLUTE)) {
                    out.dx += m.lLastX;
                    out.dy += m.lLastY;
                }
                if (m.usButtonFlags & RI_MOUSE_LEFT_BUTTON_DOWN) {
                    out.leftButtonClicked = true;
                    ++out.leftButtonClickCount;
                }
            }
            // Match the Windows x64 RAWINPUT block alignment without the SDK macro's QWORD typedef.
            constexpr size_t mask = sizeof(uint64_t) - 1;
            const size_t stride = (static_cast<size_t>(ri->header.dwSize) + mask) & ~mask;
            ri = reinterpret_cast<PRAWINPUT>(reinterpret_cast<uint8_t*>(ri) + stride);
        }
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
