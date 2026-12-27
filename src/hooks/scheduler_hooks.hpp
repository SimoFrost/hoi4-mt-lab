#pragma once

#include "core/config.hpp"
#include "threading/topology.hpp"
#include "threading/work_stealing_pool.hpp"

namespace hoi4mt::hooks {

// Installs Phase 1 scheduler hooks (GetCoreCount, CTaskWorker_Entry,
// CPdxParallelForDescriptor::ctor, CTaskSystem_WakeWorkers, CTaskWorker_Sleep)
// and initializes the unified WorkStealingPool ready for Phase 2/3 tasks.
void install_scheduler_hooks(
    const core::ThreadingConfig& cfg,
    const core::Phase2Config& p2_cfg,
    const threading::CpuTopology& topo,
    bool mimalloc_active,
    bool enable_pfor_xray = false);

void shutdown_scheduler_hooks();

// Accesses the unified WorkStealingPool (for Phase 2/3 tasks and diagnostics).
threading::WorkStealingPool* unified_pool() noexcept;

} // namespace hoi4mt::hooks
