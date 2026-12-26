#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>

namespace vrr::core {

enum class Gate { EarlyWait, NoExplicitWait, LegacyLate };
enum class PacerOwner { None, Cpu, Driver };
struct QueuePolicy {
    uint32_t maxLatency = 1;
    Gate gate = Gate::EarlyWait;
    PacerOwner owner = PacerOwner::None;
    bool repeats = false;
};
inline constexpr uint32_t kMaxGpuIterations = 4'000'000;

std::optional<QueuePolicy> ParseQueuePolicy(std::wstring_view name);
std::string_view QueuePolicyName(const QueuePolicy& policy);
std::string_view GateName(Gate gate);
bool CanCreateChain(const QueuePolicy& policy, bool chainExists);
bool CheckQueueReadback(const QueuePolicy& policy, int32_t setHr, int32_t getHr,
                        uint32_t readback, bool hasHandle);
bool SameAdapterLuid(uint32_t low, int32_t high, uint32_t otherLow, int32_t otherHigh);

enum class WaitResult { Ready, Interrupted, Timeout, Failed };
WaitResult WaitWithinBudget(uint32_t budgetMs, const std::function<uint64_t()>& nowMs,
                            const std::function<WaitResult(uint32_t)>& wait);

// NoExplicitWait still takes the allocator gate; LegacyLate moves both gates
// after simulation, never after command list reset.
template<class Admit, class Simulate>
void RunAdmissionOrder(Gate gate, Admit&& admit, Simulate&& simulate) {
    if (gate != Gate::LegacyLate) admit(gate == Gate::EarlyWait);
    simulate();
    if (gate == Gate::LegacyLate) admit(true);
}

} // namespace vrr::core
