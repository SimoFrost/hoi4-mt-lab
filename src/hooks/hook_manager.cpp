#include "hooks/hook_manager.hpp"
#include "hooks/allocator_hooks.hpp"
#include "hooks/compression_hooks.hpp"
#include "hooks/phase2_hooks.hpp"
#include "hooks/phase3_hooks.hpp"
#include "hooks/phase4_leaf_hooks.hpp"
#include "hooks/profiler_hooks.hpp"
#include "hooks/scheduler_hooks.hpp"
#include "hooks/startup_vfs_hooks.hpp"
#include "core/config.hpp"
#include "core/recovery.hpp"
#include "core/conflict_guard.hpp"
#include "core/crash_guard.hpp"
#include "core/logger.hpp"
#include "core/power_guard.hpp"
#include "profiling/trace_profiler.hpp"
#include "threading/topology.hpp"

#include <windows.h>
#include <atomic>

namespace hoi4mt::hooks {

namespace {

std::atomic<bool> g_initialized{ false };
std::atomic<bool> g_stability_marked{ false };
uint64_t g_start_tick_ms = 0;
uint64_t g_stable_threshold_ms = 60'000;

} // namespace

void check_and_mark_stable_uptime() noexcept {
    if (g_stability_marked.load(std::memory_order_relaxed)) return;
    if (g_start_tick_ms == 0) return;
    if ((GetTickCount64() - g_start_tick_ms) >= g_stable_threshold_ms) {
        if (!g_stability_marked.exchange(true, std::memory_order_acq_rel)) {
            core::CrashGuard::instance().mark_stable();
            core::log_info("[CrashGuard] Stable uptime ({}s) reached; crash counter reset to 0.",
                g_stable_threshold_ms / 1000);
        }
    }
}

void initialize_plugin(const std::filesystem::path& game_dir) {
    if (g_initialized.exchange(true)) {
        return;
    }

    const auto config_path = game_dir / "hoi4mt.toml";
    std::string cfg_warning;
    core::Config cfg = core::Config::load_or_create(config_path, cfg_warning);
    core::apply_recovery(cfg);

    const auto out_dir = std::filesystem::path(cfg.profiling.output_dir).is_absolute()
        ? std::filesystem::path(cfg.profiling.output_dir)
        : (game_dir / cfg.profiling.output_dir);

    core::Logger::instance().init(out_dir / "hoi4mt.log", core::Logger::parse_level(cfg.general.log_level));
    core::log_info("==================================================================");
    core::log_info("HOI4-MT v0.4.0 (Phase 1+2+3+4) initializing in {}", game_dir.string());
    if (!cfg_warning.empty()) {
        core::log_warn("{}", cfg_warning);
    }

    if (!cfg.general.enabled) {
        core::log_info("Plugin disabled via hoi4mt.toml [general].enabled = false. Pass-through only.");
        return;
    }

    core::log_info("[Lab4.2] recovery={} pacing={} trial={} breakdown={} AI_LPT={} spin={}",
        cfg.general.recovery_mode, cfg.phase3.enable_speed5_frame_pacing, cfg.phase3.speed5_budget_trial,
        cfg.profiling.enable_hourly_breakdown, cfg.phase2.enable_ai_lpt_scheduling, cfg.threading.enable_hybrid_spin_wait);
    // Third-party native performance plugin conflict guard (prevents dual-mimalloc heap corruption!)
    if (!cfg.general.allow_third_party_perf_coexist) {
        const auto conflict = core::detect_conflicting_perf_plugins(game_dir, true);
        if (conflict.conflict_found) {
            core::log_warn(
                "[ConflictGuard] {} — HOI4-MT entering clean pass-through sleep mode to prevent dual-allocator "
                "or duplicate-hook crashes. Please choose ONE native performance plugin (either remove plugins\\{} "
                "or uninstall HOI4-MT version.dll).",
                conflict.detail, conflict.conflicting_name);
            return;
        }
    }

    // Crash Guard & 2-crash auto Safe Mode
    const bool safe_mode = core::CrashGuard::instance().begin_session(
        out_dir, cfg.general.safe_mode_crash_threshold);
    if (safe_mode) {
        core::log_error(
            "SAFE MODE TRIGGERED! Detected {} consecutive abnormal exits (threshold={}). "
            "All hooks disabled for this launch. Inspect hoi4mt_logs/crash_*.txt and restart to retry.",
            core::CrashGuard::instance().consecutive_crashes(),
            cfg.general.safe_mode_crash_threshold);
        return;
    }

    g_start_tick_ms = GetTickCount64();
    g_stable_threshold_ms = static_cast<uint64_t>(cfg.general.stable_uptime_reset_seconds) * 1000ULL;

    // Detect CPU topology (Intel P/E EfficiencyClass + AMD multi-CCD L3 clusters)
    const auto topo = threading::CpuTopology::detect(cfg.threading);
    const std::string topo_str = topo.format_summary();
    core::CrashGuard::instance().set_topology_summary(topo_str);
    core::log_info("[Topology] {}", topo_str);

    // Initialize lock-free profiler before hooking tick functions
    profiling::TraceProfiler::instance().init(
        cfg.profiling.enable_tick_metrics,
        cfg.profiling.enable_scope_trace,
        cfg.profiling.trace_max_events_per_thread,
        cfg.profiling.summary_log_interval_days,
        out_dir);

    // Install Phase 1 + 4A early hooks:
    // 0) Win11 EcoQoS Anti-Background-Throttle (zero hooks)
    if (cfg.phase4.enable_anti_bg_throttle) {
        const auto pw = core::disable_windows_bg_throttling();
        core::log_info("[PowerGuard] Win11 anti-throttle: eco_qos_disabled={}, timer_throttle_disabled={}",
            pw.eco_qos_disabled, pw.timer_throttle_disabled);
    }

    // 1) Allocator first (minimize pre-hook Windows CRT heap allocations!)
    const bool mimalloc_active = install_allocator_hooks(cfg.allocator);

    // 1b) Phase 4A Startup VFS IAT Cache & AVX2/SSE2 zlib-ng Save/Load Compression Bridge
    install_startup_vfs_hooks(cfg.phase4, game_dir);
    install_compression_hooks(cfg.phase4);

    // 2) Scheduler / ParallelFor / Worker Pool hooks (Phase 1 + Phase 2 smart batching)
    install_scheduler_hooks(cfg.threading, cfg.phase2, topo, mimalloc_active, cfg.profiling.enable_hourly_breakdown);

    // 3) Phase 2 Read-Only Epoch Trigger Cache & AI LPT Scheduling
    install_phase2_hooks(cfg);

    // 4) Phase 3 Speed-5 Frame-Budget Pacing, Daily DAG Concurrency & Overhaul Mod Trigger Cache
    install_phase3_hooks(cfg, topo, mimalloc_active, out_dir);

    // 4b) Phase 4B Surgical Zero-RNG Simulation Leaf Accelerators
    install_phase4_leaf_hooks(cfg.phase4);

    // 5) Tick & built-in CProfileScope profiler hooks
    install_profiler_hooks(cfg, topo);

    core::log_info("HOI4-MT Phase 1+2+3+4 initialization complete.");
}

void shutdown_plugin() {
    if (!g_initialized.exchange(false)) {
        return;
    }

    // Flush profiler summaries and optional Perfetto trace JSON
    profiling::TraceProfiler::instance().shutdown();

    // Unhook non-allocator hooks cleanly (allocator hooks stay active until OS tears down process
    // so late static destructors in hoi4.exe can still safely free mimalloc allocations).
    detach_startup_vfs_hooks();
    shutdown_profiler_hooks();
    shutdown_phase4_leaf_hooks();
    shutdown_phase3_hooks();
    shutdown_phase2_hooks();
    shutdown_compression_hooks();
    shutdown_scheduler_hooks();

    core::CrashGuard::instance().mark_clean_shutdown();
    core::log_info("HOI4-MT clean shutdown complete.");
    core::Logger::instance().shutdown();
}

} // namespace hoi4mt::hooks
