#include "TestHarness.hpp"
#include "vrr/latency/AmdAntiLag2Backend.hpp"
#include "vrr/latency/ILowLatencyBackend.hpp"

#include <string>
#include <vector>

using namespace vrr::latency;

namespace {

using Mark = LatencyMarkerType;
constexpr Mark pairs[] = {Mark::SimulationStart, Mark::SimulationEnd, Mark::RenderSubmitStart,
                          Mark::RenderSubmitEnd, Mark::PresentStart, Mark::PresentEnd};

void MarkFrame(ILowLatencyBackend& backend, uint64_t id, bool flashAfterSimulationStart = false) {
    backend.BeginFrameSleep(id);
    backend.MarkInputSample(id);
    if (!flashAfterSimulationStart) backend.MarkTriggerFlash(id);
    backend.MarkSimulationStart(id);
    if (flashAfterSimulationStart) backend.MarkTriggerFlash(id);
    backend.MarkSimulationEnd(id);
    backend.MarkRenderSubmitStart(id);
    backend.MarkRenderSubmitEnd(id);
    backend.MarkEndOfFrameRendering(id);
    backend.MarkPresentStart(id);
    backend.MarkPresentEnd(id);
}

} // namespace

VRR_TEST(low_latency, marker_pair_tracker_strict) {
    FrameMarkerPairTracker tracker;
    for (auto mark : pairs) VRR_CHECK(tracker.Record(1, mark));
    // Interleaving must not confuse pairing or require consecutive IDs.
    for (auto mark : pairs) {
        VRR_CHECK(tracker.Record(4, mark));
        VRR_CHECK(tracker.Record(9, mark));
    }
    VRR_CHECK(tracker.GetCompletedFrames() == 3);
    VRR_CHECK(tracker.GetViolationCount() == 0);
    // Completed frames cannot be reopened, even across a long sequential run.
    for (uint64_t id = 10; id < 1110; ++id) {
        for (auto mark : pairs) VRR_CHECK(tracker.Record(id, mark));
    }
    for (auto mark : pairs) VRR_CHECK(!tracker.Record(1, mark));
    VRR_CHECK(!tracker.Record(0, Mark::InputSample));
    VRR_CHECK(!tracker.Record(2, Mark::SimulationEnd));
    VRR_CHECK(!tracker.Record(3, Mark::RenderSubmitEnd));
    VRR_CHECK(!tracker.Record(5, Mark::PresentEnd));
    VRR_CHECK(tracker.Record(6, Mark::PresentStart));
    VRR_CHECK(!tracker.Record(6, Mark::PresentStart));
    for (auto mark : pairs) {
        if (mark != Mark::PresentStart) VRR_CHECK(tracker.Record(6, mark));
    }
    VRR_CHECK(tracker.GetCompletedFrames() == 1103);
    VRR_CHECK(tracker.GetViolationCount() == 11);
    tracker.Reset();
    for (auto mark : pairs) VRR_CHECK(tracker.Record(1, mark));
    VRR_CHECK(tracker.GetCompletedFrames() == 1);
    VRR_CHECK(tracker.GetViolationCount() == 0);
}

VRR_TEST(low_latency, reflex_auto_cap_formulas) {
    const struct {
        double hz;
        double fps3600;
        double fps4096;
    } cases[] = {{240, 224, 225.9375}, {360, 324, 328.359375}, {480, 416, 423.75}, {540, 459, 468.80859375}};
    for (const auto& c : cases) {
        const auto cap = ComputeReflexAutoCap(c.hz);
        VRR_CHECK_NEAR(cap.refreshHz, c.hz, 1e-3);
        VRR_CHECK_NEAR(cap.formula3600Fps, c.fps3600, 1e-3);
        VRR_CHECK_NEAR(cap.formula4096Fps, c.fps4096, 1e-3);
        VRR_CHECK_NEAR(cap.margin3600Ms, 1000 / c.fps3600 - 1000 / c.hz, 1e-9);
        VRR_CHECK_NEAR(cap.margin4096Ms, 1000 / c.fps4096 - 1000 / c.hz, 1e-9);
        VRR_CHECK(cap.margin3600Ms > cap.margin4096Ms && cap.margin4096Ms > 0);
    }
    const auto zero = ComputeReflexAutoCap(0);
    VRR_CHECK(zero.formula3600Fps == 0 && zero.formula4096Fps == 0);
    VRR_CHECK(zero.margin3600Ms == 0 && zero.margin4096Ms == 0);
}

VRR_TEST(low_latency, antilag2_mock_sequence_and_idempotent_shutdown) {
    int context = 0;
    std::vector<std::string> calls;
    AmdAntiLag2Backend backend({
        [&](void** ctx, ID3D12Device*) {
            calls.emplace_back("initialize");
            *ctx = &context;
            return 0L;
        },
        [&](void* ctx, bool enabled, uint32_t maxFps) {
            VRR_CHECK(ctx == &context);
            calls.push_back(std::string(enabled ? "on:" : "off:") + std::to_string(maxFps));
            return 0L;
        },
        [&](void* ctx) {
            VRR_CHECK(ctx == &context);
            calls.emplace_back("end");
            return 0L;
        },
        [&](void* ctx) {
            VRR_CHECK(ctx == &context);
            calls.emplace_back("deinitialize");
            return 0L;
        }});

    VRR_CHECK(backend.Initialize(nullptr));
    VRR_CHECK(backend.IsSupported());
    VRR_CHECK(backend.GetMode() == LowLatencyMode::Off);
    VRR_CHECK(backend.SetMode(LowLatencyMode::Off, 4000));
    MarkFrame(backend, 1);
    VRR_CHECK(backend.SetMode(LowLatencyMode::On, 4167));
    MarkFrame(backend, 2, true);
    VRR_CHECK(backend.SetMode(LowLatencyMode::OnBoost));
    MarkFrame(backend, 3);
    const auto snap = backend.PollTelemetry();
    VRR_CHECK(snap.mode == LowLatencyMode::OnBoost);
    VRR_CHECK(snap.calledSleepCount == 3);
    VRR_CHECK(snap.flashMarkerCount == 3);
    VRR_CHECK(snap.completedMarkerFrames == 3);
    VRR_CHECK(snap.pairingViolationCount == 0);
    backend.Shutdown();
    backend.Shutdown();
    MarkFrame(backend, 4);
    VRR_CHECK(!backend.IsSupported());
    const std::vector<std::string> expected = {"initialize", "off:250", "end", "on:239", "end", "on:0", "end", "deinitialize"};
    VRR_CHECK(calls == expected);
}

VRR_TEST(low_latency, antilag2_non_amd_safe_bypass) {
    AmdAntiLag2Backend real;
    std::string err;
    VRR_CHECK(!real.Initialize(nullptr, &err));
    VRR_CHECK(!err.empty());
    VRR_CHECK(!real.IsSupported());
    VRR_CHECK(!real.SetMode(LowLatencyMode::On));
    MarkFrame(real, 1);
    VRR_CHECK(real.PollTelemetry().calledSleepCount == 0);

    std::vector<std::string> calls;
    AmdAntiLag2Backend rejected({
        [&](void**, ID3D12Device*) { calls.emplace_back("initialize"); return 1L; },
        [&](void*, bool, uint32_t) { calls.emplace_back("update"); return 0L; },
        [&](void*) { calls.emplace_back("end"); return 0L; },
        [&](void*) { calls.emplace_back("deinitialize"); return 0L; }});
    VRR_CHECK(!rejected.Initialize(nullptr)); // S_FALSE is not support.
    MarkFrame(rejected, 1);
    rejected.Shutdown();
    VRR_CHECK(!rejected.IsSupported());
    VRR_CHECK(calls == std::vector<std::string>{"initialize"});
}

VRR_TEST(low_latency, bypass_frame_pacer_rule) {
    for (auto mode : {LowLatencyMode::Off, LowLatencyMode::On, LowLatencyMode::OnBoost}) {
        VRR_CHECK(ShouldBypassExternalFramePacer(mode, 0.001));
        VRR_CHECK(ShouldBypassExternalFramePacer(mode, 4.0));
        VRR_CHECK(!ShouldBypassExternalFramePacer(mode, 0.0));
        VRR_CHECK(!ShouldBypassExternalFramePacer(mode, -1.0));
    }
}

VRR_TEST(low_latency, adapter_factory_and_reflex_null_device) {
    auto nvidia = CreateLowLatencyBackendForVendor(0x10DE);
    auto amd = CreateLowLatencyBackendForVendor(0x1002);
    auto other = CreateLowLatencyBackendForVendor(0x8086);
    VRR_CHECK(nvidia && nvidia->GetVendor() == LowLatencyVendor::NvidiaReflex);
    VRR_CHECK(amd && amd->GetVendor() == LowLatencyVendor::AmdAntiLag2);
    VRR_CHECK(other && other->GetVendor() == LowLatencyVendor::None);
    if (!nvidia || !other) return;
    for (ILowLatencyBackend* backend : {nvidia.get(), other.get()}) {
        std::string err;
        VRR_CHECK(!backend->Initialize(nullptr, &err));
        VRR_CHECK(!err.empty());
        VRR_CHECK(!backend->SetMode(LowLatencyMode::OnBoost));
        MarkFrame(*backend, 1);
        const auto snap = backend->PollTelemetry();
        VRR_CHECK(!snap.supported && !snap.pclSamplesAvailable);
        VRR_CHECK(snap.calledSleepCount == 0 && snap.flashMarkerCount == 0);
        backend->Shutdown();
        backend->Shutdown();
    }
}
