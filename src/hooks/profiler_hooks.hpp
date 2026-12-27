#pragma once

#include "core/config.hpp"
#include "threading/topology.hpp"

namespace hoi4mt::hooks {

// Installs HourlyUpdate/DailyUpdate metric hooks (and optional CProfileScope A/B trace hooks).
void install_profiler_hooks(const core::Config& cfg, const threading::CpuTopology& topo);

void shutdown_profiler_hooks();

// Allows Phase 2 hooks that own Supply/AIUpdate detours to feed timing directly into the breakdown report.
void record_breakdown_external(size_t slot_index, int64_t dt_qpc) noexcept;

} // namespace hoi4mt::hooks
