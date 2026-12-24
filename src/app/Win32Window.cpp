#include "vrr/app/Win32Window.hpp"

#include <cstring>
#include <vector>

namespace vrr::app {

Win32Window::Win32Window() = default;
Win32Window::~Win32Window() { Destroy(); }

bool Win32Window::Create(const std::wstring& title, int x, int y, int width, int height, std::string* outError) {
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

    hwnd_ = CreateWindowExW(WS_EX_APPWINDOW, wc.lpszClassName, title.c_str(), WS_POPUP | WS_VISIBLE, x, y, width, height,
                            nullptr, nullptr, hinst, this);
    if (!hwnd_) {
        if (outError) *outError = "CreateWindowExW failed";
        return false;
    }
    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);
    RegisterRawInput();
    return true;
}

void Win32Window::Destroy() {
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    rawInputRegistered_ = false;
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
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) quitRequested_ = true;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return !quitRequested_;
}

void Win32Window::ClearKeyEdges() { std::memset(keyPressedEdge_, 0, sizeof(keyPressedEdge_)); }

void Win32Window::DrainRawInput(RawInputSnapshot& out) {
    out = RawInputSnapshot{};
    if (!hwnd_) return;

    // 16-byte aligned buffer reused across calls.
    static std::vector<uint8_t> buffer;
    UINT cbSize = 0;
    GetRawInputBuffer(nullptr, &cbSize, sizeof(RAWINPUTHEADER));
    if (cbSize == 0) return;
    buffer.resize(static_cast<size_t>(cbSize) + 16);
    uintptr_t raw = reinterpret_cast<uintptr_t>(buffer.data());
    uint8_t* aligned = reinterpret_cast<uint8_t*>((raw + 15) & ~static_cast<uintptr_t>(15));

    // Drain in a loop until the raw input queue is empty (handles 4k/8k Hz bursts).
    for (;;) {
        UINT bytes = cbSize;
        UINT count = GetRawInputBuffer(reinterpret_cast<PRAWINPUT>(aligned), &bytes, sizeof(RAWINPUTHEADER));
        if (count == 0 || count == static_cast<UINT>(-1)) break;
        out.requestCount += static_cast<int>(count);

        const RAWINPUT* ri = reinterpret_cast<const RAWINPUT*>(aligned);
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
            const BYTE* next = reinterpret_cast<const BYTE*>(ri) + ri->header.dwSize;
            next = reinterpret_cast<const BYTE*>((reinterpret_cast<ULONG_PTR>(next) + 7u) & ~static_cast<ULONG_PTR>(7u));
            ri = reinterpret_cast<const RAWINPUT*>(next);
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
            if (!keyDown_[wParam]) keyPressedEdge_[wParam] = true;
            keyDown_[wParam] = true;
            if (wParam == VK_ESCAPE) quitRequested_ = true;
        }
        return 0;
    case WM_KEYUP:
        if (wParam < 256) keyDown_[wParam] = false;
        return 0;
    case WM_INPUT: {
        // Do per-message displacement handling because the app drains via GetRawInputBuffer.
        // We must touch the message with DefWindowProc to keep the raw input queue flowing.
        break;
    }
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace vrr::app
