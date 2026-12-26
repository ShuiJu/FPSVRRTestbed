#include "TestHarness.hpp"
#include "vrr/core/QueuePolicy.hpp"

#include <string>
#include <vector>

using namespace vrr::core;

VRR_TEST(queue_policy, strict_presets_and_startup_readback) {
    VRR_CHECK(!ParseQueuePolicy(L"Early1"));
    VRR_CHECK(!ParseQueuePolicy(L"early2"));
    for (const auto name : {L"legacy", L"early1", L"deep2", L"deep3"}) {
        const auto policy = ParseQueuePolicy(name);
        VRR_CHECK(policy && CanCreateChain(*policy, false));
        VRR_CHECK(!CanCreateChain(*policy, true)); // no SetMaximumFrameLatency on the live chain
        VRR_CHECK(CheckQueueReadback(*policy, 0, 0, policy->maxLatency, true));
        VRR_CHECK(!CheckQueueReadback(*policy, -1, 0, policy->maxLatency, true));
        VRR_CHECK(!CheckQueueReadback(*policy, 0, -1, policy->maxLatency, true));
        VRR_CHECK(!CheckQueueReadback(*policy, 0, 0, policy->maxLatency, false));
        VRR_CHECK(!CheckQueueReadback(*policy, 0, 0, policy->maxLatency + 1, true));
    }
    auto deep = *ParseQueuePolicy(L"deep2");
    deep.repeats = true;
    VRR_CHECK(!CanCreateChain(deep, false));
    deep.repeats = false;
    deep.owner = PacerOwner::Cpu;
    VRR_CHECK(!CanCreateChain(deep, false));
    VRR_CHECK(SameAdapterLuid(17, -10, 17, -10));
    VRR_CHECK(!SameAdapterLuid(17, -10, 17, 10));
    VRR_CHECK(!SameAdapterLuid(17, -10, 16, -10));
}

VRR_TEST(queue_policy, admission_order_and_fence_in_deep) {
    for (const auto gate : {Gate::EarlyWait, Gate::NoExplicitWait, Gate::LegacyLate}) {
        std::string order;
        RunAdmissionOrder(gate, [&](bool waitable) {
            order += "fence ";
            if (waitable) order += "waitable ";
        }, [&] { order += "simulate "; });
        if (gate == Gate::EarlyWait) VRR_CHECK(order == "fence waitable simulate ");
        if (gate == Gate::NoExplicitWait) VRR_CHECK(order == "fence simulate ");
        if (gate == Gate::LegacyLate) VRR_CHECK(order == "simulate fence waitable ");
    }
}

VRR_TEST(queue_policy, apc_preserves_deadline_and_failure_does_not_retry) {
    uint64_t now = 100;
    std::vector<uint32_t> budgets;
    const auto status = WaitWithinBudget(10, [&] { return now; }, [&](uint32_t n) {
        budgets.push_back(n);
        now += 4;
        return WaitResult::Interrupted;
    });
    const std::vector<uint32_t> expected{10, 6, 2};
    VRR_CHECK(status == WaitResult::Timeout && budgets == expected);
    for (auto terminal : {WaitResult::Failed, WaitResult::Ready, WaitResult::Timeout}) {
        unsigned calls = 0;
        const auto result = WaitWithinBudget(10, [&] { return now; }, [&](uint32_t n) {
            ++calls;
            VRR_CHECK(n == (calls == 1 ? 10u : 7u));
            now += 3;
            return calls == 1 ? WaitResult::Interrupted : terminal;
        });
        VRR_CHECK(result == terminal && calls == 2);
    }
}
