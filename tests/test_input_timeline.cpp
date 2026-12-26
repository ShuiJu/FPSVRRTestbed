#include "TestHarness.hpp"
#include "vrr/core/InputTimeline.hpp"

using namespace vrr::core;

VRR_TEST(input_timeline, axis_edges_and_local_movement) {
    InputPose p;
    ApplyPacket(p, {0,0,0,10,1,0x307,WasdW,PacketKind::Mouse,Applied | Ambiguous}, .4,.022,.022);
    VRR_CHECK_NEAR(p.pitch, -.088, 1e-14);
    VRR_CHECK(p.buttons == 2 && p.wasd == WasdW);
    p.yaw = 90;
    IntegrateMovement(p, .25);
    VRR_CHECK_NEAR(p.x, .5, 1e-14);
    VRR_CHECK_NEAR(p.z, 0, 1e-14);
    p.wasd = WasdW | WasdD;
    IntegrateMovement(p, .5);
    VRR_CHECK_NEAR(p.x, .5 + std::sqrt(.5), 1e-14);
    VRR_CHECK_NEAR(p.z, -std::sqrt(.5), 1e-14);
    IntegrateMovement(p, 60);
    VRR_CHECK(p.x == 2 && p.z == -1);
    ApplyPacket(p, {0,0,0,INT32_MIN,1}, 100,.022,.022);
    VRR_CHECK(p.pitch == 85);
    VRR_CHECK(TickToNs(5,3) == 1666666666);
    VRR_CHECK(TickToNs(INT64_MAX,UINT64_MAX) == 499999999);
    VRR_CHECK(TickToNs(INT64_MAX,1) == INT64_MAX);
}

VRR_TEST(input_timeline, independent_polling_columns) {
    for (const int64_t hz : {125,1000,4000,8000}) {
        std::vector<RawPacket> stream;
        for (int64_t i = 0; i <= 2*hz; ++i) {
            stream.push_back({i*8000/hz,0,1,0,1});
            stream.push_back({i*8000/hz,0,0,0,2,0,0,PacketKind::Keyboard});
        }
        auto r = EstimateRate(stream,8000);
        VRR_CHECK(r.packetCount == static_cast<uint64_t>(2*hz+1) && r.packetCount == r.movingCount);
        VRR_CHECK_NEAR(r.observedPacketHz, hz, .001);
        // 125 Hz does not divide a 250 ms window evenly.
        VRR_CHECK_NEAR(r.activeReportHz, hz, 2);
        VRR_CHECK(r.hardwarePollHz == 0 && r.configuredHz == 0);
        VRR_CHECK_NEAR(r.intervalP95Us, 1e6/static_cast<double>(hz), 1e-6);
        const auto shortRun = EstimateRate(std::span(stream).first(10),8000);
        VRR_CHECK(!shortRun.observedPacketHz && !shortRun.activeReportHz);
        stream.push_back({16000,0,0,0,0,0,0,PacketKind::Gap,0});
        r = EstimateRate(stream,8000);
        VRR_CHECK(!r.observedPacketHz && !r.activeReportHz);
    }
}

VRR_TEST(input_timeline, interval_histogram_counts_real_gaps_and_rounds_modes) {
    const std::array<RawPacket,5> samples{{{0,0,1,0,1}, {9999,1,1,0,1}, {19998,2,1,0,1},
                                          {31998,3,1,0,1}, {31998,4,1,0,1}}};
    const auto r = EstimateRate(samples,10000000);
    VRR_CHECK(r.intervalModesUs[0] == 1000 && r.intervalModesUs[1] == 1200);
    VRR_CHECK_NEAR(r.histogramMinUs,999.9,1e-8);
    VRR_CHECK_NEAR(r.histogramMaxUs,1200,1e-8);
    VRR_CHECK(r.intervalHistogram.front() == 2 && r.intervalHistogram.back() == 1 && r.duplicateTicks == 1);
    VRR_CHECK(EstimateRate(std::span(samples).first(1),10000000).histogramMaxUs == 0);
}
