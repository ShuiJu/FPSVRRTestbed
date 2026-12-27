#include "vrr/core/TrialSchedule.hpp"
#include "vrr/core/HumanLock.hpp"

#include <algorithm>
#include <array>

namespace vrr::core {
namespace {
struct Random {
    uint64_t seed, position = 0;
    std::size_t Below(std::size_t bound) {
        const auto n = static_cast<uint64_t>(bound);
        const auto threshold = (uint64_t{0} - n) % n;
        uint64_t value;
        do { value = SplitMix64(seed + position++); } while (value < threshold);
        return static_cast<std::size_t>(value % n);
    }
    template<class T> void Shuffle(std::vector<T>& values) {
        for (auto i = values.size(); i > 1; --i) std::swap(values[i - 1], values[Below(i)]);
    }
    std::vector<int> Balanced(std::size_t n) {
        const auto ones = n / 2 + (n % 2 ? Below(2) : 0);
        std::vector<int> out(n);
        std::fill_n(out.begin(), ones, 1);
        Shuffle(out);
        return out;
    }
};
}

TrialSchedule Counterbalance(const StudyPlan& plan, uint64_t seed) {
    TrialSchedule out;
    Random lengths{SplitMix64(seed ^ 1)}, order{SplitMix64(seed ^ 2)},
           match{SplitMix64(seed ^ 3)}, controls{SplitMix64(seed ^ 4)};
    auto remaining = plan.comparisons;
    out.practice = remaining < 8;
    while (remaining >= 8) {
        const auto length = 8 + lengths.Below(std::min(std::size_t{3}, remaining - 7));
        remaining -= length;
        out.blockSizes.push_back(length);
    }
    if (!out.practice) out.blockSizes.back() += remaining;
    const auto add = [&](std::size_t length, std::optional<std::size_t> block) {
        const auto first = order.Balanced(length), x = match.Balanced(length);
        for (std::size_t i = 0; i < length; ++i)
            out.assignments.push_back({TrialKind::Comparison, first[i] != 0, x[i] != 0, block});
    };
    if (out.practice) add(remaining, std::nullopt);
    for (std::size_t b = 0; b < out.blockSizes.size(); ++b) add(out.blockSizes[b], b);

    // Round n/4, i.e. about 20% of comparison + identical-control trials.
    std::vector<TrialAssignment> catches;
    if (plan.includeSameControls) {
        const auto same = controls.Balanced(plan.comparisons / 4 + (plan.comparisons % 4 >= 2 ? 1u : 0u));
        for (const int test : same)
            catches.push_back({test ? TrialKind::SameTest : TrialKind::SameReference, test != 0, false, std::nullopt});
    }
    for (std::size_t i = 0; i < plan.noTargetControls; ++i)
        catches.push_back({TrialKind::NoTarget, controls.Below(2) != 0, false, std::nullopt});
    controls.Shuffle(catches);
    // Uniform interleave preserving the comparison sequence (and hence its blocks).
    TrialSchedule merged{out.practice, std::move(out.blockSizes), {}};
    merged.assignments.reserve(out.assignments.size() + catches.size());
    std::size_t i = 0, j = 0;
    while (i < out.assignments.size() || j < catches.size()) {
        const auto realLeft = out.assignments.size() - i;
        if (controls.Below(realLeft + catches.size() - j) < realLeft) merged.assignments.push_back(out.assignments[i++]);
        else merged.assignments.push_back(catches[j++]);
    }
    return merged;
}

SubjectView Redact(const TrialState& state) {
    const bool segmentVisible = state.phase == PublicPhase::Countdown || state.phase == PublicPhase::Play;
    return {state.phase, state.ordinal, state.phase == PublicPhase::Countdown ? state.seconds : 0,
            segmentVisible && state.crosshair, segmentVisible ? state.segment : -1, state.session};
}

uint64_t ActiveSegmentSeed(uint64_t familySeed, unsigned segment) {
    return SplitMix64(familySeed ^ (0xDB4F0B9175AE2165ULL + segment));
}
} // namespace vrr::core
