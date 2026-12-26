#include "TestHarness.hpp"
#include "vrr/app/RawInputSource.hpp"
#include <barrier>
#include <chrono>

using namespace vrr::app;
using namespace vrr::core;
namespace {
HANDLE Fake(uintptr_t n) { return reinterpret_cast<HANDLE>(n); }
RAWMOUSE Move() { RAWMOUSE m{}; m.lLastX = 1; return m; }
}

VRR_TEST(raw_input, snapshot_generation_and_mouse_keyboard_edges) {
    PacketQueue q;
    q.Mouse(1, Fake(1), Move()); // Disarmed / UI capture.
    q.Begin(1,true);
    RAWKEYBOARD k{};
    k.MakeCode = 0x11;
    k.Flags = RI_KEY_E0;
    q.Keyboard(10,Fake(2),k);
    k.Flags = 0;
    q.Keyboard(10,Fake(2),k);
    auto snap = q.SnapshotHead();
    q.Keyboard(10,Fake(2),k);
    RAWMOUSE m = Move();
    m.usButtonFlags = RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_LEFT_BUTTON_UP | RI_MOUSE_RIGHT_BUTTON_DOWN | RI_MOUSE_BUTTON_5_DOWN;
    q.Mouse(10,Fake(1),m);
    auto batch = q.DrainPrefix(10,snap);
    VRR_CHECK(batch.packets.size() == 1);
    if (!batch.packets.empty()) VRR_CHECK(batch.packets[0].seq == 0 && batch.packets[0].wasd == WasdW);
    batch = q.DrainPrefix(9,q.SnapshotHead());
    VRR_CHECK(batch.packets.empty());
    batch = q.DrainPrefix(11,q.SnapshotHead());
    VRR_CHECK(batch.packets.size() == 2);
    if (batch.packets.size() == 2) {
        VRR_CHECK(batch.packets[0].flags == (Applied | Repeat));
        VRR_CHECK(batch.packets[1].buttons == m.usButtonFlags && batch.packets[1].flags == (Applied | Ambiguous));
        VRR_CHECK(batch.packets[1].device != batch.packets[0].device);
        VRR_CHECK(SummarizePackets(batch).leftButtonClickCount == 1);
    }
    q.Begin(2,true);
    k.Flags = RI_KEY_BREAK;
    q.Keyboard(12,Fake(2),k);
    batch = q.DrainPrefix(12,q.SnapshotHead());
    VRR_CHECK(batch.generation == 2 && batch.initialWasd == WasdW && batch.initialButtons == 18);
    VRR_CHECK(batch.packets.size() == 1 && batch.packets.front().wasd == WasdNone);
    q.Lose(13,FocusLost);
    q.Mouse(14,Fake(1),m);
    batch = q.DrainPrefix(15,q.SnapshotHead());
    VRR_CHECK(!batch.active && (batch.quality & FocusLost));
    VRR_CHECK(batch.packets.size() == 1 && batch.packets.front().kind == PacketKind::FocusLost);
}

VRR_TEST(raw_input, device_replug_anonymous_and_overflow) {
    PacketQueue q;
    q.Begin(1,true);
    q.Mouse(10,Fake(1),Move());
    auto b = q.DrainPrefix(10,q.SnapshotHead());
    if (b.packets.empty()) { VRR_CHECK(false); return; }
    auto oldId = b.packets[0].device;
    q.DeviceChange(11,Fake(1),false);
    b = q.DrainPrefix(11,q.SnapshotHead());
    VRR_CHECK(!b.active && (b.quality & DeviceChanged));
    q.DeviceChange(12,Fake(1),true);
    q.Begin(2,true);
    q.Mouse(13,Fake(1),Move());
    q.Mouse(14,nullptr,Move());
    b = q.DrainPrefix(14,q.SnapshotHead());
    VRR_CHECK(!b.active && b.packets.size() == 2);
    if (b.packets.size() == 2) VRR_CHECK(b.packets[0].device > oldId && b.packets[1].device == 0);
    q.Begin(3,true);
    for (uint64_t i=0; i <= PacketQueue::Capacity; ++i) q.Mouse(20+static_cast<int64_t>(i),Fake(1),Move());
    b = q.DrainPrefix(100000,q.SnapshotHead());
    VRR_CHECK(!b.active && (b.quality & Overflow) && b.dropped == 1 && b.packets.size() == PacketQueue::Capacity);
}

VRR_TEST(raw_input, fake_8khz_60_seconds_with_consumer_hitch) {
    constexpr int64_t count = 8000*60, group = 400; // 50 ms of injected time per group.
    PacketQueue q;
    std::barrier handoff(2);
    std::jthread producer([&] {
        q.Begin(1,true);
        for (int64_t i = 0; i != count; ++i) {
            auto m = Move();
            if (!(i % group)) m.usButtonFlags = RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_LEFT_BUTTON_UP;
            q.Mouse(i * 125,Fake(1),m);
            if ((i+1) % group == 0) { handoff.arrive_and_wait(); handoff.arrive_and_wait(); }
        }
    });
    PacketBatch b;
    int64_t seen = 0, clicks = 0;
    for (int64_t i=0; i<count; i+=group) {
        handoff.arrive_and_wait();
        if (i == 0) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        q.DrainPrefix((i+group)*125,q.SnapshotHead(),b);
        handoff.arrive_and_wait();
        for (const auto& p : b.packets) {
            VRR_CHECK(p.seq == static_cast<uint64_t>(seen) && p.tick == seen*125 && p.dx == 1);
            ++seen;
        }
        clicks += SummarizePackets(b).leftButtonClickCount;
        VRR_CHECK(!b.dropped && b.quality == PerPacket);
    }
    VRR_CHECK(seen == count && clicks == count/group);
}

namespace {
BOOL WINAPI AcceptPost(HWND, UINT, WPARAM, LPARAM) { return TRUE; }
BOOL WINAPI RejectPost(HWND, UINT, WPARAM, LPARAM) { return FALSE; }
}
VRR_TEST(raw_input, session_post_failure_keeps_committed_generation_and_state) {
    RawSessionRequest request;
    VRR_CHECK(request.Set(reinterpret_cast<HWND>(Fake(1)),true,false,AcceptPost) == 1 && request.Current() == 3);
    VRR_CHECK(request.Set(reinterpret_cast<HWND>(Fake(1)),true,true,RejectPost) == 0 && request.Current() == 3);
    VRR_CHECK(request.Set(reinterpret_cast<HWND>(Fake(1)),false,false,RejectPost) == 0 && request.Current() == 3);
    VRR_CHECK(request.Set(reinterpret_cast<HWND>(Fake(1)),false,false,AcceptPost) == 2 && request.Current() == 4);
    VRR_CHECK(request.Set(reinterpret_cast<HWND>(Fake(1)),true,false,RejectPost) == 0 && request.Current() == 4);
    VRR_CHECK(request.Set(nullptr,false,false,AcceptPost) == 0 && request.Current() == 4);
    RawInputSource stopped;
    stopped.Stop();
    VRR_CHECK(stopped.SetSession(true) == 0);
}

VRR_TEST(raw_input, free_running_spsc_wrap_stall_and_overflow) {
    constexpr int64_t count = 4 * static_cast<int64_t>(PacketQueue::Capacity);
    PacketQueue q;
    const auto push = [&](int64_t i) {
        auto m = Move();
        m.lLastX = static_cast<LONG>(i + 1);
        m.lLastY = -m.lLastX;
        q.Mouse(i * 125,Fake(1),m);
    };
    q.Begin(1,true);
    std::atomic<int64_t> consumed{0};
    std::atomic<bool> done{false};
    std::jthread producer([&] {
        for (int64_t i = 0; i < count; ++i) {
            // Bound lead well short of capacity while allowing arbitrary concurrent snapshots.
            while (i - consumed.load(std::memory_order_acquire) >= 8192) std::this_thread::yield();
            push(i);
        }
        done.store(true,std::memory_order_release);
    });
    PacketBatch b;
    int64_t seen = 0;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    for (;;) {
        const bool finished = done.load(std::memory_order_acquire);
        q.DrainPrefix(INT64_MAX,q.SnapshotHead(),b);
        for (const auto& p : b.packets) {
            VRR_CHECK(p.seq == static_cast<uint64_t>(seen) && p.tick == seen * 125 &&
                      p.dx == seen + 1 && p.dy == -p.dx && p.device == 1);
            ++seen;
        }
        consumed.fetch_add(static_cast<int64_t>(b.packets.size()),std::memory_order_release);
        if (b.dropped || finished) break;
        if (b.packets.empty()) std::this_thread::yield();
    }
    consumed.store(count,std::memory_order_release); // release a stalled producer on test failure
    producer.join();
    VRR_CHECK(seen == count && b.dropped == 0 && b.quality == PerPacket);
    q.Begin(2,true);
    for (int64_t i = count; i <= count + static_cast<int64_t>(PacketQueue::Capacity); ++i) push(i);
    q.DrainPrefix(INT64_MAX,q.SnapshotHead(),b);
    VRR_CHECK(!b.active && (b.quality & Overflow) && b.dropped == 1 && b.packets.size() == PacketQueue::Capacity);
    if (!b.packets.empty()) VRR_CHECK(b.packets.front().seq == count && b.packets.back().seq == count + PacketQueue::Capacity - 1);
}

VRR_TEST(raw_input, shortcut_wasd_is_blocked_until_key_up) {
    PacketQueue q;
    q.Begin(1,true);
    RAWKEYBOARD ctrl{}, s{};
    ctrl.MakeCode = 0x1d;
    ctrl.Flags = RI_KEY_E0;
    s.MakeCode = 0x1f;
    q.Keyboard(1, Fake(1), ctrl);
    q.Keyboard(2, Fake(1), s);
    ctrl.Flags |= RI_KEY_BREAK;
    q.Keyboard(3, Fake(1), ctrl);
    q.Keyboard(4, Fake(1), s); // repeat after releasing Ctrl
    s.Flags = RI_KEY_BREAK;
    q.Keyboard(5, Fake(1), s);
    VRR_CHECK(q.SnapshotHead() == 0);
    s.Flags = 0;
    q.Keyboard(6, Fake(1), s);
    const auto b = q.DrainPrefix(6,q.SnapshotHead());
    VRR_CHECK(b.packets.size() == 1 && b.packets.front().wasd == WasdS);
}
