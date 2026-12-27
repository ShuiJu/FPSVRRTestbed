#include "TestHarness.hpp"
#include "vrr/core/TrialSchedule.hpp"
#include <array>
#include <numeric>
#include <set>

using namespace vrr::core;

VRR_TEST(trial_schedule, hidden_balanced_reproducible_blocks) {
    std::set<std::size_t> lengths;
    for (uint64_t seed = 0; seed < 80; ++seed) for (std::size_t n = 0; n <= 80; ++n) {
        const auto schedule = Counterbalance({n, 2}, seed);
        VRR_CHECK(schedule.assignments == Counterbalance({n, 2}, seed).assignments);
        VRR_CHECK(schedule.practice == (n < 8));
        VRR_CHECK(std::accumulate(schedule.blockSizes.begin(), schedule.blockSizes.end(), std::size_t{}) == (n < 8 ? 0 : n));
        std::vector<std::array<int, 3>> blocks(schedule.blockSizes.size());
        std::array<int, 4> count{};
        for (const auto& t : schedule.assignments) {
            ++count[static_cast<std::size_t>(t.kind)];
            VRR_CHECK(t.block.has_value() == (t.kind == TrialKind::Comparison && n >= 8));
            if (t.block) { auto& b = blocks.at(*t.block); ++b[0]; b[1] += t.testFirst; b[2] += t.xMatchesA; }
        }
        VRR_CHECK(count[0] == static_cast<int>(n) && count[3] == 2);
        VRR_CHECK(std::abs(count[1] - count[2]) <= 1 && count[1] + count[2] == static_cast<int>((n + 2) / 4));
        for (std::size_t b = 0; b < blocks.size(); ++b) {
            const auto length = schedule.blockSizes[b];
            VRR_CHECK(length >= 8 && length <= (b + 1 == blocks.size() ? 17u : 10u));
            VRR_CHECK(blocks[b][0] == static_cast<int>(length));
            VRR_CHECK(std::abs(2 * blocks[b][1] - blocks[b][0]) <= 1);
            VRR_CHECK(std::abs(2 * blocks[b][2] - blocks[b][0]) <= 1);
            if (b + 1 < blocks.size()) lengths.insert(length);
        }
    }
    VRR_CHECK(lengths.size() == 3);
}

VRR_TEST(trial_schedule, redaction_and_active_family) {
    const auto [phase, ordinal, remaining, crosshair, segment, id] = Redact({{TrialKind::SameReference, false, false, 9}, PublicPhase::Mask, 4, 2, true, 1, 123});
    VRR_CHECK(id == 123);
    VRR_CHECK(phase == PublicPhase::Mask && ordinal == 4 && remaining == 0 && !crosshair && segment == -1);
    const auto countdown = Redact({{}, PublicPhase::Countdown, 4, 3, true, 1});
    VRR_CHECK(countdown.ordinal == ordinal && countdown.remaining == 3 && countdown.crosshair && countdown.segment == 1);
    VRR_CHECK(ActiveSegmentSeed(42,0) != ActiveSegmentSeed(42,1));
    VRR_CHECK(ActiveSegmentSeed(42,0) == ActiveSegmentSeed(42,0));
}

VRR_TEST(trial_schedule, quick_4_trial_omits_controls_and_balances_order) {
    for (uint64_t seed = 0; seed < 40; ++seed) {
        const auto schedule = Counterbalance({4, 0, false}, seed);
        VRR_CHECK(schedule.practice);
        VRR_CHECK(schedule.blockSizes.empty());
        VRR_CHECK(schedule.assignments.size() == 4);
        int testFirst = 0;
        for (const auto& t : schedule.assignments) {
            VRR_CHECK(t.kind == TrialKind::Comparison);
            if (t.testFirst) ++testFirst;
        }
        VRR_CHECK(testFirst == 2);
    }
}
