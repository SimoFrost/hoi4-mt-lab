#include "core/config.hpp"

#include <toml++/toml.hpp>
#include <algorithm>
#include <fstream>

namespace hoi4mt::core {

namespace {

constexpr const char* kDefaultToml = R"(# HOI4-MT Native Multithreading Plugin Configuration (v0.4.0 - Phase 1+2+3+4)
# Place next to hoi4.exe and version.dll. Restart game after editing.

[general]
enabled = true
log_level = "info"
safe_mode_crash_threshold = 2
stable_uptime_reset_seconds = 60
allow_third_party_perf_coexist = false

[allocator]
enable_mimalloc = true

[threading]
enable_topology_affinity = true
pin_main_thread = true
worker_threads = 0
prefer_p_cores = true
prefer_single_ccd = true
allow_smt = false
enable_dynamic_chunking = true
parallel_for_chunks_per_thread = 4
parallel_for_min_items = 8
enable_wake_all_fix = true
enable_hybrid_spin_wait = true
adaptive_spin = false
spin_microseconds = 80
unified_pool_threads = 0

[profiling]
enable_tick_metrics = true
enable_scope_trace = false
enable_hourly_breakdown = false
trace_max_events_per_thread = 65536
summary_log_interval_days = 30
output_dir = "hoi4mt_logs"

[phase2]
enable_smart_pfor_batching = true
enable_balanced_chunking = false
balanced_chunks_per_thread = 8
pfor_fine_batch_threshold = 4096
pfor_fine_max_chunk = 32
pfor_serial_threshold = 2
enable_readonly_trigger_cache = true
enable_ai_lpt_scheduling = true
compact_lpt = false

[phase3]
enable_speed5_frame_pacing = true
speed5_frame_budget_ms = 42.0
speed5_max_ticks_per_frame = 6
stop_batch_on_daily = true
speed5_alert_interval_ms = 100
enable_daily_dag_concurrency = true
enable_mod_trigger_cache = true

[phase4]
enable_anti_bg_throttle = true
enable_startup_vfs_cache = true
enable_zlib_ng_bridge = true
enable_leaf_math_cache = true
enable_leaf_simd_accel = true
)";

} // namespace

void Config::write_default(const std::filesystem::path& config_path) {
    std::error_code ec;
    if (config_path.has_parent_path()) {
        std::filesystem::create_directories(config_path.parent_path(), ec);
    }
    std::ofstream out(config_path, std::ios::out | std::ios::trunc);
    if (out.is_open()) {
        out << kDefaultToml;
    }
}

Config Config::load_or_create(const std::filesystem::path& config_path, std::string& out_warning) {
    Config cfg{};
    out_warning.clear();

    std::error_code ec;
    if (!std::filesystem::exists(config_path, ec)) {
        write_default(config_path);
        return cfg;
    }

    try {
        toml::table tbl = toml::parse_file(config_path.string());

        if (auto gen = tbl["general"].as_table()) {
            cfg.general.recovery_mode = (*gen)["recovery_mode"].value_or(true);
            cfg.general.enabled = (*gen)["enabled"].value_or(cfg.general.enabled);
            cfg.general.log_level = (*gen)["log_level"].value_or(cfg.general.log_level);
            cfg.general.safe_mode_crash_threshold = std::clamp(
                (*gen)["safe_mode_crash_threshold"].value_or(cfg.general.safe_mode_crash_threshold), 1, 10);
            cfg.general.stable_uptime_reset_seconds = std::clamp(
                (*gen)["stable_uptime_reset_seconds"].value_or(cfg.general.stable_uptime_reset_seconds), 5, 3600);
            cfg.general.allow_third_party_perf_coexist = (*gen)["allow_third_party_perf_coexist"].value_or(
                cfg.general.allow_third_party_perf_coexist);
        }

        if (auto alloc = tbl["allocator"].as_table()) {
            cfg.allocator.lazy_commit = (*alloc)["lazy_commit"].value_or(true);
            cfg.allocator.enable_mimalloc = (*alloc)["enable_mimalloc"].value_or(cfg.allocator.enable_mimalloc);
        }

        if (auto thr = tbl["threading"].as_table()) {
            cfg.threading.enable_topology_affinity = (*thr)["enable_topology_affinity"].value_or(cfg.threading.enable_topology_affinity);
            cfg.threading.pin_main_thread = (*thr)["pin_main_thread"].value_or(cfg.threading.pin_main_thread);
            cfg.threading.worker_threads = std::clamp((*thr)["worker_threads"].value_or(cfg.threading.worker_threads), 0, 63);
            cfg.threading.prefer_p_cores = (*thr)["prefer_p_cores"].value_or(cfg.threading.prefer_p_cores);
            cfg.threading.prefer_single_ccd = (*thr)["prefer_single_ccd"].value_or(cfg.threading.prefer_single_ccd);
            cfg.threading.allow_smt = (*thr)["allow_smt"].value_or(cfg.threading.allow_smt);
            cfg.threading.enable_dynamic_chunking = (*thr)["enable_dynamic_chunking"].value_or(cfg.threading.enable_dynamic_chunking);
            cfg.threading.parallel_for_chunks_per_thread = std::clamp(
                (*thr)["parallel_for_chunks_per_thread"].value_or(cfg.threading.parallel_for_chunks_per_thread), 1, 16);
            cfg.threading.parallel_for_min_items = std::clamp(
                (*thr)["parallel_for_min_items"].value_or(cfg.threading.parallel_for_min_items), 2, 1024);
            cfg.threading.enable_wake_all_fix = (*thr)["enable_wake_all_fix"].value_or(cfg.threading.enable_wake_all_fix);
            cfg.threading.enable_hybrid_spin_wait = (*thr)["enable_hybrid_spin_wait"].value_or(cfg.threading.enable_hybrid_spin_wait);
            cfg.threading.adaptive_spin = (*thr)["adaptive_spin"].value_or(cfg.threading.adaptive_spin);
            cfg.threading.spin_microseconds = std::clamp(
                (*thr)["spin_microseconds"].value_or(cfg.threading.spin_microseconds), 0, 5000);
            cfg.threading.unified_pool_threads = std::clamp(
                (*thr)["unified_pool_threads"].value_or(cfg.threading.unified_pool_threads), 0, 63);
        }

        if (auto prof = tbl["profiling"].as_table()) {
            cfg.profiling.enable_tick_metrics = (*prof)["enable_tick_metrics"].value_or(cfg.profiling.enable_tick_metrics);
            cfg.profiling.enable_scope_trace = (*prof)["enable_scope_trace"].value_or(cfg.profiling.enable_scope_trace);
            cfg.profiling.enable_hourly_breakdown = (*prof)["enable_hourly_breakdown"].value_or(cfg.profiling.enable_hourly_breakdown);
            cfg.profiling.trace_max_events_per_thread = std::clamp(
                (*prof)["trace_max_events_per_thread"].value_or(cfg.profiling.trace_max_events_per_thread),
                1024u, 2097152u);
            cfg.profiling.summary_log_interval_days = std::clamp(
                (*prof)["summary_log_interval_days"].value_or(cfg.profiling.summary_log_interval_days), 1, 3650);
            cfg.profiling.output_dir = (*prof)["output_dir"].value_or(cfg.profiling.output_dir);
        }

        if (auto p2 = tbl["phase2"].as_table()) {
            cfg.phase2.enable_smart_pfor_batching = (*p2)["enable_smart_pfor_batching"].value_or(cfg.phase2.enable_smart_pfor_batching);
            cfg.phase2.supply_split = (*p2)["supply_split"].value_or(false);
            cfg.phase2.enable_balanced_chunking = (*p2)["enable_balanced_chunking"].value_or(cfg.phase2.enable_balanced_chunking);
            cfg.phase2.balanced_chunks_per_thread = std::clamp(
                (*p2)["balanced_chunks_per_thread"].value_or(cfg.phase2.balanced_chunks_per_thread), 3, 32);
            cfg.phase2.pfor_fine_batch_threshold = std::clamp(
                (*p2)["pfor_fine_batch_threshold"].value_or(cfg.phase2.pfor_fine_batch_threshold), 16, 16384);
            cfg.phase2.pfor_fine_max_chunk = std::clamp(
                (*p2)["pfor_fine_max_chunk"].value_or(cfg.phase2.pfor_fine_max_chunk), 2, 256);
            cfg.phase2.pfor_serial_threshold = std::clamp(
                (*p2)["pfor_serial_threshold"].value_or(cfg.phase2.pfor_serial_threshold), 0, 8);
            cfg.phase2.enable_readonly_trigger_cache = (*p2)["enable_readonly_trigger_cache"].value_or(cfg.phase2.enable_readonly_trigger_cache);
            cfg.phase2.enable_ai_lpt_scheduling = (*p2)["enable_ai_lpt_scheduling"].value_or(cfg.phase2.enable_ai_lpt_scheduling);
            cfg.phase2.compact_lpt = (*p2)["compact_lpt"].value_or(cfg.phase2.compact_lpt);
        }

        if (auto p3 = tbl["phase3"].as_table()) {
            cfg.phase3.enable_speed5_frame_pacing = (*p3)["enable_speed5_frame_pacing"].value_or(cfg.phase3.enable_speed5_frame_pacing);
            cfg.phase3.speed5_budget_trial = (*p3)["speed5_budget_trial"].value_or(false);
            cfg.phase3.speed5_frame_budget_ms = std::clamp(
                (*p3)["speed5_frame_budget_ms"].value_or(cfg.phase3.speed5_frame_budget_ms), 8.0, 120.0);
            cfg.phase3.speed5_max_ticks_per_frame = std::clamp(
                (*p3)["speed5_max_ticks_per_frame"].value_or(cfg.phase3.speed5_max_ticks_per_frame), 1, 12);
            cfg.phase3.stop_batch_on_daily = (*p3)["stop_batch_on_daily"].value_or(cfg.phase3.stop_batch_on_daily);
            cfg.phase3.speed5_alert_interval_ms = std::clamp(
                (*p3)["speed5_alert_interval_ms"].value_or(cfg.phase3.speed5_alert_interval_ms), 0, 1000);
            cfg.phase3.enable_daily_dag_concurrency = (*p3)["enable_daily_dag_concurrency"].value_or(cfg.phase3.enable_daily_dag_concurrency);
            cfg.phase3.enable_mod_trigger_cache = (*p3)["enable_mod_trigger_cache"].value_or(cfg.phase3.enable_mod_trigger_cache);
        }

        if (auto p4 = tbl["phase4"].as_table()) {
            cfg.phase4.enable_anti_bg_throttle = (*p4)["enable_anti_bg_throttle"].value_or(cfg.phase4.enable_anti_bg_throttle);
            cfg.phase4.enable_startup_vfs_cache = (*p4)["enable_startup_vfs_cache"].value_or(cfg.phase4.enable_startup_vfs_cache);
            cfg.phase4.enable_zlib_ng_bridge = (*p4)["enable_zlib_ng_bridge"].value_or(cfg.phase4.enable_zlib_ng_bridge);
            cfg.phase4.enable_leaf_math_cache = (*p4)["enable_leaf_math_cache"].value_or(cfg.phase4.enable_leaf_math_cache);
            cfg.phase4.enable_leaf_simd_accel = (*p4)["enable_leaf_simd_accel"].value_or(cfg.phase4.enable_leaf_simd_accel);
        }
    } catch (const toml::parse_error& err) {
        out_warning = std::string("Failed to parse hoi4mt.toml (falling back to defaults): ") + err.what();
    } catch (const std::exception& err) {
        out_warning = std::string("Config error (falling back to defaults): ") + err.what();
    }

    return cfg;
}

} // namespace hoi4mt::core
