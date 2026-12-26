#include "TestHarness.hpp"
#include "vrr/core/FrameTrace.hpp"

using namespace vrr::core;

VRR_TEST(frame_trace, present_ring_wrap_and_chain_identity) {
    PresentTraceRing ring(2);
    ring.Push({.contentId = 1, .presentId = 1, .chainEpoch = 5});
    ring.Push({.contentId = 1, .presentId = 2, .kind = FrameKind::Repeat, .chainEpoch = 5});
    ring.Push({.contentId = 2, .presentId = 3, .chainEpoch = 5, .hr = -1});
    VRR_CHECK(!ring.Find(5, 1) && ring.Dropped() == 1);
    VRR_CHECK(ring.Find(5, 3)->hr == -1 && ring.Latest()->presentId == 3);
    VRR_CHECK(ring.Snapshot().front().kind == FrameKind::Repeat);
    ring.Clear();
    VRR_CHECK(!ring.Latest() && !ring.Find(5, 3));
    ring.Push({.contentId = 1, .presentId = 42, .chainEpoch = 6});
    ring.Push({.contentId = 2, .presentId = 44, .chainEpoch = 6});
    VRR_CHECK(!ring.Find(5, 3) && ring.Find(6, 42) && ring.Find(6, 44));
    VRR_CHECK(!ring.Find(6, 43));
    ring.Push({.contentId = 3, .presentId = 45, .chainEpoch = 6});
    VRR_CHECK(!ring.Find(6, 42) && ring.Find(6, 44) && ring.Find(6, 45));
    VRR_CHECK(!ring.Find(5, 44) && ring.Dropped() == 1);
}

VRR_TEST(frame_trace, load_ring_never_overwrites_or_uses_backbuffer_index) {
    LoadTraceRing ring;
    const auto a = ring.ReserveLoadSlot(0);
    VRR_CHECK(a && a.slot == 0 && a.generation == 1);
    VRR_CHECK(!ring.ReserveLoadSlot(0));
    const FrameTrace frame{.contentId = 1, .presentId = 2, .fence = 20, .chainEpoch = 1,
                           .loadSerial = a.loadSerial, .loadGeneration = a.generation,
                           .backbufferIndex = 2, .loadRingSlot = a.slot};
    VRR_CHECK(ring.Commit(a, frame));
    VRR_CHECK(!ring.Commit(a, frame));
    VRR_CHECK(!ring.Ready(0, 19));
    VRR_CHECK(!ring.ReserveLoadSlot(3) && ring.Missing() == 1);
    const auto ready = ring.Ready(0, 20);
    VRR_CHECK(ready && ready->contentId == 1 && ready->presentId == 2 && ready->fence == 20);
    VRR_CHECK(!ring.ReserveLoadSlot(6)); // completed alone is insufficient; not yet released
    VRR_CHECK(!ring.Release(*ready, 19));
    VRR_CHECK(ring.Release(*ready, 20) && ring.Empty());
    const auto b = ring.ReserveLoadSlot(9);
    VRR_CHECK(b && b.slot == 0 && b.generation == 4);
    VRR_CHECK(!ring.Release(*ready, 999));
}

VRR_TEST(frame_trace, gpu_clock_alignment_requires_bracket) {
    const auto result = AlignGpuTick(1200, 1000, 100, {1000, 500, true}, {1500, 552, true});
    VRR_CHECK(result.qpc == 520);
    VRR_CHECK(result.calibrationDriftMs == 20.0);
    VRR_CHECK(!AlignGpuTick(1501, 1000, 100, {1000, 500, true}, {1500, 552, true}).qpc);
    VRR_CHECK(!AlignGpuTick(1200, 1000, 100, {}, {1500, 552, true}).qpc);
}

VRR_TEST(frame_trace, successful_application_present_gaps_use_raw_clock) {
    FrameTrace frames[] = {
        {.kind = FrameKind::Content, .presentIn = 100},
        {.kind = FrameKind::Repeat, .presentIn = 110},
        {.kind = FrameKind::Repeat, .presentIn = 115, .hr = -1},
        {.kind = FrameKind::Content, .presentIn = 121},
        {.kind = FrameKind::Mask, .presentIn = 122},
        {.kind = FrameKind::Content, .presentIn = 150},
        {.kind = FrameKind::Content, .presentIn = 180, .chainEpoch = 2},
    };
    const auto gaps = SummarizePresentGaps(frames, 1000, 100);
    VRR_CHECK(gaps.samples == 2 && gaps.overRefresh == 1);
    VRR_CHECK(gaps.p99Ms == 11 && gaps.maxMs == 11);
    PresentTally tally;
    for (const auto& f : frames) tally.Record(f.hr);
    tally.Record(0x087A0001);
    VRR_CHECK(tally.attempts == 8 && tally.successes == 6 && tally.failures == 2 && tally.occluded == 1);
}
