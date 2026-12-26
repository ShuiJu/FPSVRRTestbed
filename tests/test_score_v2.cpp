#include "TestHarness.hpp"
#include "vrr/core/ScoreV2.hpp"
#include <atomic>
#include <barrier>
#include <thread>

using namespace vrr::core;
namespace {
// Independent struct.pack('<...') / zlib fixture, including raw PLAN digest and full file CRC.
constexpr std::string_view kGold =
    "56525253434f524502000000400000000000000006000000e803000000000000feffffffffffffff64000000000000000100"
    "000000000000c7020000000000004d455441010001004400000000000000400600009a9999999999d93fba490c022b87963f"
    "ba490c022b87963f000000000000000000000000000000000000000000000000010000000000000000000000000000005343"
    "4e4501000100a400000000000000010000000100000000000000000000000000000000000000000000000000000080b2e60e"
    "000000000000000000000040333333333333fb3fcdccccccccccf83fcdcccccccccc1340000000000000f83f9a9999999999"
    "0140000000000000f8bfa4703d0ad7a3c03f0000000000000000666666666666fa3f00000000000000000000000000000000"
    "00000000000000000000000000805640800700003804000000000000504c414e01000100bb000000000000007b2273636865"
    "6d61223a312c2270617468223a224c656761637953696e65222c22747261636b6572223a224e6f6e65222c226d6f74696f6e"
    "53656564223a2230303030303030303030303030303030222c226d6f766556657273696f6e223a312c226c69676874696e67"
    "223a224272696768744e65757472616c222c22706172616d73223a5b5d2c2277616c6c73223a5b5d2c226576656e7473223a"
    "5b5d2c22646967657374223a2234623634613037313766353232326434227d504b5453010001002800000000000000640000"
    "00000000000000000000000000000000000a0000000100000001000000010000000000000043555453010001004000000000"
    "0000000000000000000000ffffffffffffffff00000000000000000000000000000000640000000000000000000000000000"
    "00010000000000000000e1f50500000000484954530100000018000000000000006400000000000000000000000000000000"
    "00000000000000af0cd838"
;
std::vector<uint8_t> Gold() {
    std::vector<uint8_t> bytes;
    const auto unhex = [](char c) { return c <= '9' ? c-'0' : c-'a'+10; };
    for (size_t i = 0; i < kGold.size(); i+=2) bytes.push_back(static_cast<uint8_t>(16*unhex(kGold[i])+unhex(kGold[i+1])));
    return bytes;
}
void Patch(std::vector<uint8_t>& b, size_t at, size_t width, uint64_t value) {
    for (size_t i = 0; i < width; ++i) b[at+i] = static_cast<uint8_t>(value >> (8*i));
}
void Crc(std::vector<uint8_t>& b) {
    Patch(b,b.size()-4,4,ScoreCrc32(std::span(b).first(b.size()-4)));
}
size_t Find(const std::vector<uint8_t>& b, std::string_view text) {
    const auto pos = std::search(b.begin(),b.end(),text.begin(),text.end());
    return static_cast<size_t>(pos-b.begin());
}
}

VRR_TEST(score_v2, independent_gold_concurrent_first_read_and_two_round_trips) {
    const auto gold = Gold();
    std::atomic<int> passed{};
    std::barrier start(8);
    std::vector<std::jthread> readers;
    for (int i=0; i<8; ++i) readers.emplace_back([&] {
        start.arrive_and_wait();
        ScoreDocument d; std::string error;
        if (DecodeScoreV2(gold,d,error) && d.packets.size() == 1 && d.hits.size() == 1) ++passed;
    });
    readers.clear();
    VRR_CHECK(passed == 8);
    const std::string crc = "123456789";
    VRR_CHECK(ScoreCrc32({reinterpret_cast<const uint8_t*>(crc.data()),crc.size()}) == 0xcbf43926u);
    ScoreDocument d; std::string error;
    if (!DecodeScoreV2(gold,d,error)) { VRR_CHECK(false); return; }
    VRR_CHECK(d.originQpc == -2 && d.cuts[0].lastSeq == kEmptySequence && d.cuts[1].lastSeq == 0);
    VRR_CHECK(d.scene.track.anim0 == 250000000 && d.scene.track.speed == 2);
    VRR_CHECK_NEAR(ReplayAt(d,100000000,ReplayClock::OriginalCuts).camera.pitch,-.088,1e-14);
    for (int i=0; i<2; ++i) {
        std::vector<uint8_t> bytes;
        VRR_CHECK(EncodeScoreV2(d,bytes,error) && bytes == gold);
        VRR_CHECK(DecodeScoreV2(bytes,d,error));
    }
    VRR_CHECK(Find(gold,"APLY") == gold.size());
}

VRR_TEST(score_v2, corrupted_required_optional_and_digest) {
    const auto gold = Gold();
    ScoreDocument d; std::string error;
    VRR_CHECK(DecodeScoreV2(gold,d,error));
    auto test = [&](size_t at, uint8_t value) {
        auto b = gold; b[at] = value; Crc(b);
        VRR_CHECK(!DecodeScoreV2(b,d,error));
        VRR_CHECK(d.originQpc == -2 && d.packets.size() == 1); // failure preserves selection
    };
    const auto plan = Find(gold,"PLAN");
    test(plan+16,' ');
    test(Find(gold,"\"digest\":\"")+10,'X');
    test(Find(gold,"SCNE")+16+16,1); // Valid layout, but wrong digest.
    test(Find(gold,"PKTS")+16+36,1);
    test(Find(gold,"CUTS")+16+32+8,1);
    test(Find(gold,"CUTS")+16+32+31,128); // signed elapsed ns
    test(Find(gold,"META")+8,255);
    auto b = gold;
    b.back() ^= 1;
    VRR_CHECK(!DecodeScoreV2(b,d,error));
    const auto hits = Find(gold,"HITS");
    std::copy_n("FUTR",4,b.begin()+static_cast<std::ptrdiff_t>(hits)); Crc(b);
    VRR_CHECK(DecodeScoreV2(b,d,error) && d.hits.empty());
    b[hits+6] = 1; Crc(b);
    VRR_CHECK(!DecodeScoreV2(b,d,error));
    b[hits+6] = 0;
    std::copy_n("APLY",4,b.begin()+static_cast<std::ptrdiff_t>(hits)); Crc(b);
    VRR_CHECK(!DecodeScoreV2(b,d,error));
    std::copy_n("META",4,b.begin()+static_cast<std::ptrdiff_t>(hits)); Crc(b);
    VRR_CHECK(!DecodeScoreV2(b,d,error));
}

VRR_TEST(score_v2, measured_prefix_same_tick_and_bound_animation) {
    ScoreDocument d;
    d.scene.track = LegacySine(MovingTargetId::Near5m,2,ToTimeNs(.5));
    d.scene.yaw0 = 90;
    d.durationTicks = ToTimeNs(.3);
    const auto t = ToTimeNs(.1);
    d.packets = {{t,0,0,0,1,0,WasdW,PacketKind::Keyboard}, {t,1,0,10,2,3,WasdW,PacketKind::Mouse,Applied | Ambiguous}};
    d.cuts = {{},{t,0,1,t},{t,1,2,t},{d.durationTicks,1,3,d.durationTicks}};
    d.hits = {{t,1,0,0}};
    std::vector<uint8_t> bytes; std::string error;
    VRR_CHECK(EncodeScoreV2(d,bytes,error));
    ScoreReplay player; player.Reset(d);
    const auto first = player.AtCut(d,1);
    VRR_CHECK(first.lastSeq == 0 && first.camera.pitch == 0);
    const auto second = player.AtCut(d,2);
    VRR_CHECK(second.lastSeq == 1 && second.camera.buttons == 0);
    VRR_CHECK_NEAR(second.camera.pitch,-.088,1e-14);
    const auto last = player.AtCut(d,3);
    VRR_CHECK(last.lastSeq == 1);
    VRR_CHECK_NEAR(last.camera.x,.4,1e-12);
    VRR_CHECK_NEAR(last.target.head.x,Evaluate(Compile(d.scene.track,{},0),d.durationTicks).head.x,1e-12);
    VRR_CHECK(player.AtCut(d,0).lastSeq == kEmptySequence);
    VRR_CHECK(player.At(d,t,ReplayClock::EventTime).lastSeq == 1);
    d.packets.clear(); d.hits.clear(); d.cuts = {{},{d.durationTicks,kEmptySequence,1,d.durationTicks}};
    VRR_CHECK(EncodeScoreV2(d,bytes,error));
}

VRR_TEST(score_v2, segmented_and_causal_replay) {
    ScoreDocument d;
    d.scene.track = LegacySine(MovingTargetId::Near5m);
    d.scene.track.kind = PathKind::CoverPeek;
    d.scene.layout = 2;
    d.scene.track.z = 5;
    d.keys = {{{0,100000000,0,0,0,1},0}};
    const double z = .75*d.scene.track.z;
    d.plan.walls = {{{-.9,0,z-.05,.9,2.4,z+.05},11}};
    std::vector<uint8_t> bytes; std::string error;
    ScoreDocument decoded;
    VRR_CHECK(EncodeScoreV2(d,bytes,error) && DecodeScoreV2(bytes,decoded,error));
    const auto scene = ReplayAt(decoded,0,ReplayClock::EventTime);
    VRR_CHECK(CanReplay(decoded) && scene.evaluable && scene.practice && scene.practice->wall);
    ++d.plan.walls[0].material;
    VRR_CHECK(!EncodeScoreV2(d,bytes,error));
    d.scene.track.kind = PathKind::ReactiveADAD;
    d.scene.layout = 3;
    d.plan.walls.clear();
    d.plan.tracker = ScoreTracker::CausalTrackerV1;
    d.plan.params = {1,2,3,4,5,6,7};
    VRR_CHECK(!EncodeScoreV2(d,bytes,error)); // V1 controller constants are frozen.
    d.plan.params.assign(kCausalTrackerV1.begin(),kCausalTrackerV1.end());
    VRR_CHECK(EncodeScoreV2(d,bytes,error) && DecodeScoreV2(bytes,decoded,error));
    const auto passive = ReplayAt(decoded,0,ReplayClock::OriginalCuts);
    VRR_CHECK(CanReplay(decoded) && passive.practice && !passive.practice->wall);
}

VRR_TEST(score_v2, human_plan_reuses_saved_profile_and_eye_height) {
    ScoreDocument d;
    d.scene.track = LegacySine(MovingTargetId::Mid15m,1.3,ToTimeNs(.35));
    d.scene.targetId = static_cast<uint32_t>(MovingTargetId::Mid15m);
    d.scene.eyeY = 1.8;
    d.durationTicks = ToTimeNs(.5);
    d.cuts.push_back({d.durationTicks,kEmptySequence,1,d.durationTicks});
    d.plan.tracker = ScoreTracker::HumanLockV1;
    d.plan.motionSeed = 42;
    HumanParams params;
    params.eyeY = d.scene.eyeY;
    params.profile.values[1] = .29;
    d.plan.params.assign(params.profile.values.begin(),params.profile.values.end());
    const auto t = ToTimeNs(.33);
    const auto reference = QueryLock(MakeLockPlan(d.scene.track,LockStyle::HumanLockV1,42,d.durationTicks,params),t);
    std::vector<uint8_t> bytes;
    std::string error;
    ScoreDocument decoded;
    VRR_CHECK(EncodeScoreV2(d,bytes,error) && DecodeScoreV2(bytes,decoded,error));
    const auto actual = ReplayAt(decoded,t,ReplayClock::EventTime);
    VRR_CHECK(actual.evaluable);
    VRR_CHECK_NEAR(actual.camera.yaw,reference.yawDeg,1e-12);
    VRR_CHECK_NEAR(actual.camera.pitch,reference.pitchDeg,1e-12);
}

VRR_TEST(score_v2, trackers_agree_on_origin_between_replay_clocks) {
    ScoreDocument d;
    d.scene.track = LegacySine(MovingTargetId::Mid15m,1.3,ToTimeNs(.35));
    d.scene.targetId = static_cast<uint32_t>(MovingTargetId::Mid15m);
    d.scene.yaw0 = 123;
    d.scene.pitch0 = -42;
    d.durationTicks = ToTimeNs(.5);
    d.cuts.push_back({d.durationTicks,kEmptySequence,1,d.durationTicks});
    for (auto tracker : {ScoreTracker::Perfect,ScoreTracker::HumanLockV1}) {
        d.plan.tracker = tracker;
        if (tracker == ScoreTracker::HumanLockV1) {
            const HumanProfile profile;
            d.plan.params.assign(profile.values.begin(),profile.values.end());
        }
        ScoreReplay indexed; indexed.Reset(d);
        const auto cut = indexed.AtCut(d,0);
        const auto original = ReplayAt(d,0,ReplayClock::OriginalCuts);
        const auto events = ReplayAt(d,0,ReplayClock::EventTime);
        VRR_CHECK(cut.evaluable && original.evaluable && events.evaluable);
        VRR_CHECK(events.camera.yaw != d.scene.yaw0 && events.camera.pitch != d.scene.pitch0);
        VRR_CHECK(cut.camera.yaw == events.camera.yaw && cut.camera.pitch == events.camera.pitch);
        VRR_CHECK(original.camera.yaw == events.camera.yaw && original.camera.pitch == events.camera.pitch);
    }
}
