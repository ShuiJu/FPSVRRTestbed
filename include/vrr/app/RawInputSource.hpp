#pragma once

#include "vrr/core/InputTimeline.hpp"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <atomic>
#include <memory>
#include <thread>

namespace vrr::app {

struct RawInputSnapshot {
    int32_t dx = 0, dy = 0;
    bool leftButtonClicked = false;
    int leftButtonClickCount = 0, requestCount = 0;
};
RawInputSnapshot SummarizePackets(core::PacketBatch&);

// Only the producer thread calls Begin/End/Lose/Mouse/Keyboard/DeviceChange.
// Tests use the same producer methods without creating or registering a window.
class PacketQueue {
public:
    static constexpr uint64_t Capacity = 65536;
    PacketQueue();
    void Begin(uint64_t generation, bool armed);
    void End();
    void Lose(int64_t tick, uint32_t quality);
    void DeviceChange(int64_t tick, HANDLE, bool arrival);
    void Mouse(int64_t tick, HANDLE, const RAWMOUSE&);
    void Keyboard(int64_t tick, HANDLE, const RAWKEYBOARD&, bool shortcutModifier = false);
    uint64_t SnapshotHead() const { return head_.value.load(std::memory_order_acquire); }
    core::PacketBatch DrainPrefix(int64_t cut, uint64_t headExclusive);
    void DrainPrefix(int64_t cut, uint64_t headExclusive, core::PacketBatch&);
    bool Armed() const { return armed_.load(std::memory_order_relaxed); }
private:
    struct alignas(64) Index { std::atomic<uint64_t> value{}; std::byte padding[64 - sizeof(value)]{}; };
    struct alignas(64) Slots { std::array<core::RawPacket, Capacity> packets; std::array<uint64_t, Capacity> generations; };
    static_assert(sizeof(Index) == 64);
    Index head_, tail_;
    std::unique_ptr<Slots> slots_;
    struct Device { HANDLE handle = nullptr; core::PacketKind kind{}; uint32_t id = 0; };
    std::array<Device, 256> devices_{};
    std::atomic<uint64_t> dropped_{}, state_{}; // generation above initial keys/buttons, armed and quality
    uint64_t generation_ = 0;
    uint32_t nextId_ = 1, mouse_ = 0, keyboard_ = 0, quality_ = 0;
    uint8_t modifiers_ = 0, shortcutWasd_ = 0, wasd_ = 0, buttons_ = 0, initialWasd_ = 0, initialButtons_ = 0;
    int64_t lastTick_ = 0;
    std::atomic<bool> armed_{};
    void PublishState();
    uint32_t DeviceId(HANDLE, core::PacketKind, int64_t);
    bool CheckTick(int64_t);
    void Push(core::RawPacket);
};

// A failed post does not consume an epoch or change the accepted request.
class RawSessionRequest {
public:
    uint64_t Set(HWND hwnd, bool armed, bool newEpoch, decltype(&PostMessageW) post = PostMessageW);
    uint64_t Current() const { return request_.load(std::memory_order_acquire); }
    void ClearArmed() { request_.fetch_and(~uint64_t{1}, std::memory_order_release); }
private:
    std::atomic<uint64_t> request_{};
};

class RawInputSource {
public:
    RawInputSource();
    ~RawInputSource();
    bool Start(HWND foreground);
    void Stop();
    uint64_t SetSession(bool armed, bool newEpoch = false);
    bool ElevatedPriority() const { return elevated_; }
    void NotifyFocusLost();
    void Sample(core::PacketBatch&);
    bool Running() const { return worker_.joinable(); }
    uint64_t Frequency() const { return hz_; }
    static int64_t Now();
private:
    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT OnMessage(HWND, UINT, WPARAM, LPARAM);
    bool InForeground() const;
    void Pump(std::stop_token);
    PacketQueue queue_;
    std::jthread worker_;
    HWND foreground_ = nullptr;
    DWORD foregroundThread_ = 0;
    uint64_t hz_ = 0;
    bool elevated_ = false;
    std::atomic<unsigned> ready_{};
    std::atomic<HWND> receiver_{};
    RawSessionRequest session_;
    uint64_t appliedRequest_ = 0;
    alignas(RAWINPUT) std::array<std::byte, 4096> rawBuffer_{};
};

} // namespace vrr::app
