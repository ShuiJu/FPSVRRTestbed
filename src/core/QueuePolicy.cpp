#include "vrr/core/QueuePolicy.hpp"

namespace vrr::core {

std::optional<QueuePolicy> ParseQueuePolicy(std::wstring_view name) {
    if (name == L"legacy") return QueuePolicy{1, Gate::LegacyLate};
    if (name == L"early1") return QueuePolicy{1, Gate::EarlyWait};
    if (name == L"deep2") return QueuePolicy{2, Gate::NoExplicitWait};
    if (name == L"deep3") return QueuePolicy{3, Gate::NoExplicitWait};
    return std::nullopt;
}

std::string_view QueuePolicyName(const QueuePolicy& p) {
    if (p.maxLatency == 1 && p.gate == Gate::LegacyLate && !p.repeats) return "legacy";
    if (p.maxLatency == 1 && p.gate == Gate::EarlyWait) return "early1";
    if (p.gate == Gate::NoExplicitWait && !p.repeats && p.owner != PacerOwner::Cpu) {
        if (p.maxLatency == 2) return "deep2";
        if (p.maxLatency == 3) return "deep3";
    }
    return "invalid";
}

std::string_view GateName(Gate gate) {
    switch (gate) {
    case Gate::EarlyWait: return "EarlyWait";
    case Gate::NoExplicitWait: return "NoExplicitWait";
    case Gate::LegacyLate: return "LegacyLate";
    }
    return "invalid";
}

bool CanCreateChain(const QueuePolicy& policy, bool chainExists) {
    return !chainExists && QueuePolicyName(policy) != "invalid";
}

bool CheckQueueReadback(const QueuePolicy& policy, int32_t setHr, int32_t getHr,
                        uint32_t readback, bool hasHandle) {
    return setHr >= 0 && getHr >= 0 && readback == policy.maxLatency && hasHandle;
}

bool SameAdapterLuid(uint32_t low, int32_t high, uint32_t otherLow, int32_t otherHigh) {
    return low == otherLow && high == otherHigh;
}

WaitResult WaitWithinBudget(uint32_t budgetMs, const std::function<uint64_t()>& nowMs,
                            const std::function<WaitResult(uint32_t)>& wait) {
    const auto start = nowMs();
    auto remaining = budgetMs;
    for (;;) {
        const auto result = wait(remaining);
        if (result != WaitResult::Interrupted) return result;
        const auto elapsed = nowMs() - start;
        if (elapsed >= budgetMs) return WaitResult::Timeout;
        remaining = budgetMs - static_cast<uint32_t>(elapsed);
    }
}

} // namespace vrr::core
