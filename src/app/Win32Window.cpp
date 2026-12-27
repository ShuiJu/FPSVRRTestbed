#include "vrr/app/Win32Window.hpp"

#include <algorithm>
#include <cstring>

namespace vrr::app {

namespace {
Key NavigationKey(WPARAM vk) {
    switch (vk) {
    case VK_ESCAPE: return Key::Escape;
    case VK_F1: return Key::F1;
    case VK_TAB: return Key::Tab;
    case 'L': return Key::L;
    case 'K': return Key::K;
    case VK_SPACE: return Key::Space;
    case 'F': return Key::F;
    case '1': return Key::Bright;
    case '2': return Key::Dark;
    case 'O': return Key::O;
    case 'S': return Key::S;
    case 'G': return Key::G;
    default: return Key::Other;
    }
}
}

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
    const DWORD style = WS_POPUP;
    hwnd_ = CreateWindowExW(exStyle, wc.lpszClassName, title.c_str(), style, x, y, width, height,
                            nullptr, nullptr, hinst, this);
    if (!hwnd_) {
        if (outError) *outError = "CreateWindowExW failed";
        return false;
    }
    visible_ = visible;
    if (visible_) {
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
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
    if (!deferredNavigation_) ClearKeyEdges();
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
    keyMessages_.clear();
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
    if (msg == WM_CLOSE) {
        keyMessages_.push_back({{++nextSeq_, Key::Other, EdgeKind::Close}, msg, wParam, lParam});
        if (!deferredNavigation_) RequestQuit();
        return 0;
    }
    if (msg == WM_DESTROY) {
        RequestQuit();
        PostQuitMessage(0);
        return 0;
    }
    if (msg == WM_KILLFOCUS) {
        std::memset(keyDown_, 0, sizeof(keyDown_));
        std::memset(keyPressedEdge_, 0, sizeof(keyPressedEdge_));
        keyMessages_.push_back({{++nextSeq_, Key::Other, EdgeKind::FocusLost}, msg, wParam, lParam});
    }
    if ((msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP) && wParam < 256) {
        const bool down = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
        const bool repeat = down && (keyDown_[wParam] || (lParam & (LPARAM{1} << 30)) != 0);
        keyDown_[wParam] = down;
        const Key key = NavigationKey(wParam);
        if (down && !repeat) keyPressedEdge_[wParam] = true;
        if (deferredNavigation_ && key != Key::Other) {
            keyMessages_.push_back({{++nextSeq_, key, down ? EdgeKind::Down : EdgeKind::Up, repeat,
                                     keyDown_[VK_CONTROL], keyDown_[VK_MENU]}, msg, wParam, lParam});
            return 0;
        }
        if (key == Key::Escape) return 0;
    }
    const LRESULT handled = externalHook_ ? externalHook_(hwnd, msg, wParam, lParam) : 0;
    switch (msg) {
    case WM_SETCURSOR:
        if (cursorHidden_ && LOWORD(lParam) == HTCLIENT) {
            SetCursor(nullptr);
            return TRUE;
        }
        break;
    default:
        break;
    }
    return handled ? handled : DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace vrr::app
