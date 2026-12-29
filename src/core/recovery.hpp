#pragma once
#include "core/config.hpp"
namespace hoi4mt::core {
// Apply once before installing hooks, including when the old TOML is missing.
inline void apply_recovery(Config& cfg) noexcept {
    if (!cfg.general.recovery_mode || !cfg.general.enabled) return;
    // Keep the original tick loop. Never consult the V3 budget winner.
    cfg.phase3.speed5_budget_trial = false;
    cfg.phase3.speed5_alert_interval_ms = 0;
    cfg.threading.worker_threads = 0;
    cfg.phase3.enable_speed5_frame_pacing = false;
    cfg.phase3.speed5_max_ticks_per_frame = 1;
    cfg.phase3.enable_daily_dag_concurrency = false;
    // Retain coarse tick metrics if requested. Skip per-stage timing and AI sampling.
    cfg.profiling.enable_hourly_breakdown = false;
    cfg.profiling.enable_scope_trace = false;
    cfg.phase2.enable_ai_lpt_scheduling = false;
    cfg.phase2.enable_smart_pfor_batching = false;
    cfg.phase2.enable_balanced_chunking = false;
    cfg.threading.enable_dynamic_chunking = false;
    cfg.threading.enable_topology_affinity = false;
    cfg.threading.pin_main_thread = false;
    cfg.threading.enable_hybrid_spin_wait = false;
    cfg.threading.enable_wake_all_fix = false;
}
}
