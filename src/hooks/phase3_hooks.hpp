#pragma once

#include "core/config.hpp"
#include "threading/topology.hpp"

namespace hoi4mt::hooks {

// Installs Phase 3 optimizations:
// - Pillar 3A: Singleplayer Speed-5 Adaptive Frame-Budget Tick Pacing + Alert Manager Throttling
// - Pillar 3B: Cross-Subsystem Daily DAG Concurrency (AirDaily || NavyDaily with strict barrier join)
// - Pillar 3C: Overhaul Mod Pure Read-Only Epoch Trigger Cache (CDecision::IsAvailable, CFocusBranch::IsAllowed)
void install_phase3_hooks(
    const core::Config& cfg,
    const threading::CpuTopology& topo,
    bool mimalloc_active, const std::filesystem::path& out_dir);

void shutdown_phase3_hooks();

// Called by profiler_hooks inside detour_hourly_update / detour_daily_update
// to keep CGameState* fresh and scope Daily DAG execution cleanly.
void phase3_on_hourly_update(void* gamestate) noexcept;
void phase3_on_daily_update_begin(void* gamestate) noexcept;
void phase3_on_daily_update_end() noexcept;

} // namespace hoi4mt::hooks
