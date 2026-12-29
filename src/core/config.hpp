#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace hoi4mt::core {

struct GeneralConfig {
    bool enabled = true;
    bool recovery_mode = true;
    std::string log_level = "info";
    int safe_mode_crash_threshold = 2;
    int stable_uptime_reset_seconds = 60;
    bool allow_third_party_perf_coexist = false;
};

struct AllocatorConfig {
    bool lazy_commit = true;
    bool enable_mimalloc = true;
};

struct ThreadingConfig {
    bool enable_topology_affinity = true;
    bool pin_main_thread = true;
    int worker_threads = 0; // 0 = auto
    bool prefer_p_cores = true;
    bool prefer_single_ccd = true;
    bool allow_smt = false;
    bool enable_dynamic_chunking = true;
    int parallel_for_chunks_per_thread = 4;
    int parallel_for_min_items = 8;
    bool enable_wake_all_fix = true;
    bool enable_hybrid_spin_wait = true;
    bool adaptive_spin = false;
    int spin_microseconds = 80;
    int unified_pool_threads = 0; // 0 = auto
};

struct ProfilingConfig {
    bool enable_tick_metrics = true;
    bool enable_scope_trace = false;
    bool enable_hourly_breakdown = false;
    uint32_t trace_max_events_per_thread = 65536;
    int summary_log_interval_days = 30;
    std::string output_dir = "hoi4mt_logs";
};

struct Phase2Config {
    bool supply_split = false;
    bool enable_smart_pfor_batching = true;
    bool enable_balanced_chunking = false; // Opt-in: vanilla job_type==1 (3 chunks/thread) is empirically optimal on 8C
    int balanced_chunks_per_thread = 8;
    int pfor_fine_batch_threshold = 4096;
    int pfor_fine_max_chunk = 32;
    int pfor_serial_threshold = 2;

    bool enable_readonly_trigger_cache = true;
    bool enable_ai_lpt_scheduling = true;
    bool compact_lpt = false;
};

struct Phase3Config {
    // Pillar 3A: Adaptive Speed-5 Frame-Budget Tick Pacing (Singleplayer only)
    bool enable_speed5_frame_pacing = true;
    bool speed5_budget_trial = false;
    double speed5_frame_budget_ms = 42.0;    // Empirically optimal knee: ~21-32 FPS UI while cutting render overhead 45-83%
    int speed5_max_ticks_per_frame = 6;      // Hard cap on ticks per render frame (1 = vanilla)
    bool stop_batch_on_daily = true;         // Always yield to render right after 00:00 DailyUpdate
    int speed5_alert_interval_ms = 100;      // Throttle alert_manager_update to 10Hz on SP Speed 5 (0 = disabled)

    // Pillar 3B: Cross-Subsystem Daily DAG Concurrency (AirDaily || NavyDaily)
    bool enable_daily_dag_concurrency = true;

    // Pillar 3C: Overhaul Mod Pure Read-Only Script Trigger Cache
    bool enable_mod_trigger_cache = true;
};

struct Phase4Config {
    // Pillar 4A: Zero-Signature Startup VFS Cache, Win11 EcoQoS Anti-Throttle & AVX2 zlib-ng Bridge
    bool enable_anti_bg_throttle = true;
    bool enable_startup_vfs_cache = true;
    bool enable_zlib_ng_bridge = true;

    // Pillar 4B: Surgical Zero-RNG, 0-LSB Bit-Exact Core Simulation Leaf Accelerators
    bool enable_leaf_math_cache = true; // CFixedPoint::Sqrt TLS memo + CMap::GetDistance LUT
    bool enable_leaf_simd_accel = true; // CModifier::GetValue / CVariableMap::Find CPUID-dispatched SIMD
};

struct Config {
    GeneralConfig general;
    AllocatorConfig allocator;
    ThreadingConfig threading;
    ProfilingConfig profiling;
    Phase2Config phase2;
    Phase3Config phase3;
    Phase4Config phase4;

    static Config load_or_create(const std::filesystem::path& config_path, std::string& out_warning);
    static void write_default(const std::filesystem::path& config_path);
};

} // namespace hoi4mt::core
