#include "vrr/app/RawInputSource.hpp"
#include <algorithm>
#include <cstring>

namespace vrr::app {
using namespace core;
namespace {
constexpr UINT kSession = WM_APP + 1, kStop = WM_APP + 2, kBlur = WM_APP + 3;
constexpr auto kClass = L"VRR.PacketQpc";
constexpr uint64_t kArmed = 128;
}

RawInputSnapshot SummarizePackets(PacketBatch& batch) {
    int64_t dx = 0, dy = 0;
    RawInputSnapshot s;
    for (const auto& p : batch.packets) {
        if (p.kind != PacketKind::Mouse || !(p.flags & Applied)) continue;
        ++s.requestCount; dx += p.dx; dy += p.dy;
        if (p.buttons & 1u) ++s.leftButtonClickCount;
    }
    if (dx < INT32_MIN || dx > INT32_MAX || dy < INT32_MIN || dy > INT32_MAX) batch.quality |= Overflow;
    s.dx = static_cast<int32_t>(std::clamp<int64_t>(dx,INT32_MIN,INT32_MAX));
    s.dy = static_cast<int32_t>(std::clamp<int64_t>(dy,INT32_MIN,INT32_MAX));
    s.leftButtonClicked = s.leftButtonClickCount != 0;
    return s;
}

PacketQueue::PacketQueue() : slots_(std::make_unique<Slots>()) {}
void PacketQueue::PublishState() {
    state_.store((generation_ << 17) | (static_cast<uint64_t>(initialButtons_) << 12) |
                 (static_cast<uint64_t>(initialWasd_) << 8) | quality_ | (Armed() ? kArmed : 0),std::memory_order_release);
}
void PacketQueue::Begin(uint64_t generation, bool armed) {
    generation_ = generation; quality_ = PerPacket;
    // Keep enumerated device identities within the source lifetime, but reselect on a new epoch.
    if (!Armed()) { mouse_ = 0; keyboard_ = 0; modifiers_ = shortcutWasd_ = wasd_ = buttons_ = 0; }
    initialWasd_ = wasd_; initialButtons_ = buttons_;
    armed_.store(armed,std::memory_order_relaxed); PublishState();
}
void PacketQueue::End() { armed_.store(false,std::memory_order_relaxed); PublishState(); }
void PacketQueue::Lose(int64_t tick, uint32_t quality) {
    if (!Armed()) return;
    quality_ |= quality;
    wasd_ = 0;
    Push({std::max(tick,lastTick_),0,0,0,0,0,0,quality == FocusLost ? PacketKind::FocusLost : PacketKind::Gap,0});
    End();
}
void PacketQueue::DeviceChange(int64_t tick, HANDLE handle, bool) {
    for (auto& d : devices_) if (d.id && d.handle == handle) d = {};
    Lose(tick,DeviceChanged);
}
uint32_t PacketQueue::DeviceId(HANDLE handle, PacketKind kind, int64_t tick) {
    if (!handle) { Lose(tick,DeviceChanged); return 0; }
    Device* vacant = nullptr;
    for (auto& d : devices_) {
        if (d.handle == handle && d.kind == kind) return d.id;
        if (!d.id && !vacant) vacant = &d;
    }
    if (!vacant || !nextId_) { Lose(tick,DeviceChanged); return 0; }
    *vacant = {handle,kind,nextId_++};
    return vacant->id;
}
bool PacketQueue::CheckTick(int64_t tick) {
    if (tick >= lastTick_) return true;
    Lose(lastTick_,ClockError);
    return false;
}
void PacketQueue::Push(RawPacket p) {
    lastTick_ = p.tick;
    const auto h = head_.value.load(std::memory_order_relaxed);
    const auto t = tail_.value.load(std::memory_order_acquire);
    if (h-t >= Capacity) {
        dropped_.fetch_add(1,std::memory_order_relaxed);
        quality_ |= Overflow; End(); return;
    }
    p.seq = h;
    slots_->packets[h & (Capacity-1)] = p;
    slots_->generations[h & (Capacity-1)] = generation_;
    head_.value.store(h+1,std::memory_order_release);
}
void PacketQueue::Mouse(int64_t tick, HANDLE h, const RAWMOUSE& m) {
    if (!Armed() || !CheckTick(tick)) return;
    const auto id = DeviceId(h,PacketKind::Mouse,tick);
    if (!id) return;
    if (!mouse_) mouse_ = id;
    if (id != mouse_) return;
    if (m.usFlags & MOUSE_MOVE_ABSOLUTE) { Lose(tick,ClockError); return; }
    const auto buttons = static_cast<uint16_t>(m.usButtonFlags & 1023u);
    if (!m.lLastX && !m.lLastY && !buttons && (m.usButtonFlags & (RI_MOUSE_WHEEL | RI_MOUSE_HWHEEL))) return;
    const uint32_t flags = Applied | ((buttons & (buttons >> 1) & 0x155u) ? Ambiguous : 0u);
    for (unsigned i = 0; i != 5; ++i) {
        const auto mask = static_cast<uint8_t>(1u << i);
        if (buttons & (1u << (2*i))) buttons_ |= mask;
        if (buttons & (2u << (2*i))) buttons_ &= static_cast<uint8_t>(~mask);
    }
    Push({tick,0,m.lLastX,m.lLastY,id,buttons,wasd_,PacketKind::Mouse,flags});
}
void PacketQueue::Keyboard(int64_t tick, HANDLE h, const RAWKEYBOARD& k, bool shortcutModifier) {
    if (!Armed() || !CheckTick(tick) || (k.Flags & RI_KEY_E1)) return;
    const bool down = !(k.Flags & RI_KEY_BREAK);
    if (k.MakeCode == 0x1d || k.MakeCode == 0x38) {
        const auto mask = static_cast<uint8_t>(1u << ((k.MakeCode == 0x38 ? 2 : 0) + !!(k.Flags & RI_KEY_E0)));
        if (down) modifiers_ |= mask;
        else modifiers_ &= static_cast<uint8_t>(~mask);
        return;
    }
    if (k.Flags & RI_KEY_E0) return;
    uint8_t key = 0;
    switch (k.MakeCode) {
        case 0x11: key = WasdW; break;
        case 0x1e: key = WasdA; break;
        case 0x1f: key = WasdS; break;
        case 0x20: key = WasdD; break;
        default: return;
    }
    if (down && !(wasd_ & key) && (modifiers_ || shortcutModifier)) shortcutWasd_ |= key;
    if (shortcutWasd_ & key) {
        if (!down) shortcutWasd_ &= static_cast<uint8_t>(~key);
        return;
    }
    const auto id = DeviceId(h,PacketKind::Keyboard,tick);
    if (!id) return;
    if (!keyboard_) keyboard_ = id;
    if (id != keyboard_) return;
    const bool repeat = down && (wasd_ & key);
    if (down) wasd_ |= key; else wasd_ &= static_cast<uint8_t>(~key);
    Push({tick,0,0,0,id,0,wasd_,PacketKind::Keyboard,Applied | (repeat ? Repeat : 0u)});
}
PacketBatch PacketQueue::DrainPrefix(int64_t cut, uint64_t headExclusive) {
    PacketBatch b; DrainPrefix(cut,headExclusive,b); return b;
}
void PacketQueue::DrainPrefix(int64_t cut, uint64_t headExclusive, PacketBatch& b) {
    b.packets.clear(); b.cut = cut;
    // State may be newer than the head snapshot; generation tags safely discard stale slots.
    const auto status = state_.load(std::memory_order_acquire);
    b.generation = status >> 17; b.active = (status & kArmed) != 0;
    b.initialWasd = static_cast<uint8_t>((status >> 8) & 15u);
    b.initialButtons = static_cast<uint8_t>((status >> 12) & 31u);
    auto t = tail_.value.load(std::memory_order_relaxed);
    for (; t < headExclusive; ++t) {
        const auto& p = slots_->packets[t & (Capacity-1)];
        if (p.tick > cut) break;
        if (slots_->generations[t & (Capacity-1)] == b.generation) b.packets.push_back(p);
    }
    tail_.value.store(t,std::memory_order_release);
    b.quality = static_cast<uint32_t>(status & 63u); b.dropped = dropped_.load(std::memory_order_relaxed);
}

int64_t RawInputSource::Now() { LARGE_INTEGER t{}; QueryPerformanceCounter(&t); return t.QuadPart; }
RawInputSource::RawInputSource() { LARGE_INTEGER f{}; if (QueryPerformanceFrequency(&f)) hz_ = static_cast<uint64_t>(f.QuadPart); }
RawInputSource::~RawInputSource() { Stop(); }
bool RawInputSource::Start(HWND foreground) {
    if (!foreground || !IsWindowVisible(foreground) || !hz_ || Running()) return false;
    foreground_ = foreground; foregroundThread_ = GetWindowThreadProcessId(foreground_,nullptr);
    ready_.store(0,std::memory_order_relaxed);
    worker_ = std::jthread([this](std::stop_token st) { Pump(st); });
    ready_.wait(0,std::memory_order_acquire);
    if (ready_.load(std::memory_order_acquire) == 1) return true;
    worker_.join(); return false;
}
void RawInputSource::Stop() {
    if (!Running()) return;
    worker_.request_stop();
    if (auto hwnd = receiver_.load(std::memory_order_acquire)) {
        if (!PostMessageW(hwnd,kStop,0,0)) PostThreadMessageW(GetThreadId(worker_.native_handle()),WM_QUIT,0,0);
    }
    worker_.join(); session_.ClearArmed();
}
uint64_t RawSessionRequest::Set(HWND hwnd, bool armed, bool newEpoch, decltype(&PostMessageW) post) {
    if (!hwnd) return 0;
    const auto old = Current();
    if (!newEpoch && armed == ((old & 1) != 0)) return old >> 1;
    const auto next = (old >> 1) + 1;
    const auto request = (next << 1) | static_cast<uint64_t>(armed);
    // Carry the request in the message: the worker can dispatch it even before PostMessageW returns.
    if (!post(hwnd,kSession,static_cast<uint32_t>(request),static_cast<LPARAM>(request >> 32))) return 0;
    request_.store(request,std::memory_order_release);
    return next;
}
uint64_t RawInputSource::SetSession(bool armed, bool newEpoch) {
    return session_.Set(receiver_.load(std::memory_order_acquire),armed,newEpoch);
}
void RawInputSource::NotifyFocusLost() {
    if (auto hwnd = receiver_.load(std::memory_order_acquire)) PostMessageW(hwnd,kBlur,0,0);
}
void RawInputSource::Sample(PacketBatch& b) {
    const auto head = queue_.SnapshotHead();
    const auto cut = Now();
    queue_.DrainPrefix(cut,head,b);
    const auto request = session_.Current();
    if (!(request & 1) || b.generation != (request >> 1)) { b.packets.clear(); b.active = false; }
}
bool RawInputSource::InForeground() const {
    if (GetForegroundWindow() != foreground_) return false;
    GUITHREADINFO info{}; info.cbSize = sizeof(info);
    return GetGUIThreadInfo(foregroundThread_,&info) && info.hwndFocus == foreground_ &&
           !(info.flags & (GUI_INMENUMODE | GUI_INMOVESIZE | GUI_POPUPMENUMODE | GUI_SYSTEMMENUMODE));
}
LRESULT CALLBACK RawInputSource::Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
    }
    auto* self = reinterpret_cast<RawInputSource*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    return self ? self->OnMessage(hwnd,msg,wp,lp) : DefWindowProcW(hwnd,msg,wp,lp);
}
LRESULT RawInputSource::OnMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_INPUT) {
        const auto tick = Now();
        if (queue_.Armed() && GET_RAWINPUT_CODE_WPARAM(wp) == RIM_INPUT) {
            if (!InForeground()) queue_.Lose(tick,FocusLost);
            else if (session_.Current() == appliedRequest_) {
                // Always provide the full bounded capacity, including room for vendor extensions.
                UINT size = static_cast<UINT>(rawBuffer_.size());
                const UINT read = GetRawInputData(reinterpret_cast<HRAWINPUT>(lp),RID_INPUT,rawBuffer_.data(),&size,sizeof(RAWINPUTHEADER));
                constexpr size_t offset = offsetof(RAWINPUT,data);
                RAWINPUT raw{};
                if (read != UINT_MAX && read >= offset && read <= rawBuffer_.size())
                    std::memcpy(&raw,rawBuffer_.data(),std::min<size_t>(read,sizeof(raw)));
                if (read == UINT_MAX || read < offset || read > rawBuffer_.size() || read != raw.header.dwSize)
                    queue_.Lose(tick,ClockError);
                else if (raw.header.dwType == RIM_TYPEMOUSE && read >= offset + sizeof(RAWMOUSE))
                    queue_.Mouse(tick,raw.header.hDevice,raw.data.mouse);
                else if (raw.header.dwType == RIM_TYPEKEYBOARD && read >= offset + sizeof(RAWKEYBOARD))
                    queue_.Keyboard(tick,raw.header.hDevice,raw.data.keyboard,
                        ((GetAsyncKeyState(VK_CONTROL) | GetAsyncKeyState(VK_MENU)) & 0x8000) != 0);
                else queue_.Lose(tick,ClockError);
            }
        }
        return DefWindowProcW(hwnd,msg,wp,lp);
    }
    if (msg == WM_INPUT_DEVICE_CHANGE) { queue_.DeviceChange(Now(),reinterpret_cast<HANDLE>(lp),wp == GIDC_ARRIVAL); return 0; }
    if (msg == kBlur) { queue_.Lose(Now(),FocusLost); return 0; }
    if (msg == kSession) {
        const auto request = (static_cast<uint64_t>(lp) << 32) | static_cast<uint32_t>(wp);
        if (request != appliedRequest_) {
            appliedRequest_ = request;
            if (!(request & 1)) queue_.End();
            else { queue_.Begin(request >> 1,true); if (!InForeground()) queue_.Lose(Now(),FocusLost); }
        }
        return 0;
    }
    if (msg == kStop) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(hwnd,msg,wp,lp);
}
void RawInputSource::Pump(std::stop_token st) {
    elevated_ = SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_ABOVE_NORMAL) != FALSE;
    if (!elevated_) SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_NORMAL);
    const auto instance = GetModuleHandleW(nullptr);
    WNDCLASSW cls{}; cls.hInstance = instance; cls.lpfnWndProc = &Proc; cls.lpszClassName = kClass;
    const auto registered = RegisterClassW(&cls);
    HWND hwnd = nullptr;
    if (registered || GetLastError() == ERROR_CLASS_ALREADY_EXISTS)
        hwnd = CreateWindowExW(WS_EX_NOACTIVATE,kClass,L"",0,0,0,0,0,HWND_MESSAGE,nullptr,instance,this);
    RAWINPUTDEVICE devices[]{{1,2,RIDEV_DEVNOTIFY,hwnd},{1,6,RIDEV_DEVNOTIFY,hwnd}};
    const bool ok = hwnd && RegisterRawInputDevices(devices,2,sizeof(RAWINPUTDEVICE));
    if (ok) receiver_.store(hwnd,std::memory_order_release);
    ready_.store(ok ? 1u : 2u,std::memory_order_release); ready_.notify_one();
    if (ok) {
        MSG msg{};
        while (!st.stop_requested() && GetMessageW(&msg,nullptr,0,0) > 0) DispatchMessageW(&msg);
        queue_.End();
        receiver_.store(nullptr,std::memory_order_release);
        for (auto& d : devices) { d.dwFlags = RIDEV_REMOVE; d.hwndTarget = nullptr; }
        RegisterRawInputDevices(devices,2,sizeof(RAWINPUTDEVICE));
    }
    if (hwnd) DestroyWindow(hwnd);
    if (registered) UnregisterClassW(kClass,instance);
}

} // namespace vrr::app
