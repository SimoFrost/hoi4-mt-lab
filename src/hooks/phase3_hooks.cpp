#include "hooks/phase3_hooks.hpp"
#include "hooks/phase2_hooks.hpp"
#include "hooks/signatures.hpp"
#include "core/aob_scanner.hpp"
#include "core/crash_guard.hpp"
#include "core/logger.hpp"
#include "core/offset_resolver.hpp"
#include "core/phase2_caches.hpp"
#include "core/phase3_pacing.hpp"
#include "core/budget_trial.hpp"
#include <fstream>
#include "profiling/trace_profiler.hpp"
#include "threading/work_stealing_pool.hpp"

#include <safetyhook.hpp>
#include <windows.h>
#include <immintrin.h>

#include <atomic>
#include <cstdint>
#include <memory>

namespace hoi4mt::hooks {

namespace {

// Pillar 4D: Struct offsets automatically extracted from hoi4.exe machine code via Zydis at startup!
// Zero hardcoded offsets: if a future HOI4 patch shifts layout and Zydis cannot verify a field,
// only that specific feature safely sleeps.
uintptr_t g_off_gamestate_num_players = 0;
uintptr_t g_off_gamestate_speed       = 0;
uintptr_t g_off_gamestate_navy_mgr    = 0;
uintptr_t g_off_idler_is_paused       = 0;
uintptr_t g_off_idler_modal_paused    = 0;
bool g_frame_state_offsets_valid      = false;
bool g_navy_offset_valid              = false;

SafetyHookInline g_hook_tick_cmd_execute;
SafetyHookInline g_hook_update_speed_timer;
SafetyHookInline g_hook_idler_idle;
SafetyHookInline g_hook_alert_update;
SafetyHookInline g_hook_air_daily;
SafetyHookInline g_hook_navy_daily;
SafetyHookInline g_hook_decision_avail;

core::Phase3Config g_p3_cfg{};
int64_t g_fresh_window_ticks = 0;      // 2.0 seconds
int64_t g_alert_min_interval_qpc = 0;  // speed5_alert_interval_ms in QPC ticks

// Live pointers refreshed every frame/tick on main thread (guarded by freshness timestamp)
std::atomic<void*> g_gamestate{ nullptr };
std::atomic<int64_t> g_gamestate_qpc{ 0 };
std::atomic<void*> g_idler{ nullptr };
std::atomic<int64_t> g_idler_qpc{ 0 };

// Alert throttling state (main thread only)
int64_t g_last_alert_qpc = 0;

// Daily DAG Concurrency state (main thread + 1 dedicated helper worker)
std::unique_ptr<threading::WorkStealingPool> g_dag_pool;
void* g_daily_gamestate = nullptr;
void* g_navy_dag_done_mgr = nullptr;
bool g_in_daily_update = false;

// Pillar 3C thread-local zero-lock cache (4096 slots -> 96 KB/thread, L2-resident)
thread_local core::DirectMappedEpochCache<uint8_t, 4096> tl_decision_cache;

// Padded telemetry counters (ZERO cross-core false sharing!)
alignas(64) std::atomic<uint64_t> g_stat_batches_total{ 0 };
alignas(64) std::atomic<uint64_t> g_stat_extra_ticks{ 0 };
alignas(64) std::atomic<uint64_t> g_stat_stop_budget{ 0 };
alignas(64) std::atomic<uint64_t> g_stat_stop_daily{ 0 };
alignas(64) std::atomic<uint64_t> g_stat_stop_input{ 0 };
alignas(64) std::atomic<uint64_t> g_stat_stop_pause{ 0 };
alignas(64) std::atomic<uint64_t> g_stat_stop_max{ 0 };
alignas(64) std::atomic<uint64_t> g_stat_alerts_exec{ 0 };
alignas(64) std::atomic<uint64_t> g_stat_alerts_skip{ 0 };
alignas(64) std::atomic<uint64_t> g_stat_dag_overlaps{ 0 };
alignas(64) std::atomic<uint64_t> g_stat_dag_saved_qpc{ 0 };

alignas(64) std::atomic<uint64_t> g_dec_hits{ 0 };
alignas(64) std::atomic<uint64_t> g_dec_misses{ 0 };
alignas(64) std::atomic<uint64_t> g_dec_bypass{ 0 };

thread_local uint64_t tl_dec_hits = 0;
thread_local uint64_t tl_dec_misses = 0;
thread_local uint64_t tl_dec_bypass = 0;

thread_local bool tl_in_tick_batch = false;
core::BudgetTrial trial{};
std::filesystem::path trial_file;
void record_trial(int64_t now,int64_t frequency,bool valid,bool daily) {
    if(!trial.add(now,frequency,valid,daily))return;
    const int i=trial.block-1;
    core::log_info("[SpeedTrial] block={}/8 budget={} ms/day={:.2f} days/s={:.4f} excluded_days={}",
        i+1,trial.sequence[i],trial.ms[i]/5,5000.0/trial.ms[i],trial.rejected);
    if(trial.winner){
        bool saved=false;
        try{
            std::ofstream out(trial_file);
            out<<trial.winner<<std::endl;
            saved=out.good();
        }catch(...){}
        core::log_info("[SpeedTrial] selected={} A60_days/s={:.4f} B100_days/s={:.4f} saved={}",
            trial.winner,5000.0/trial.score(60),5000.0/trial.score(100),saved);
    }
}

inline bool sample_live_frame_state(int64_t now_qpc, core::Speed5FrameState& out) noexcept {
    if (!g_frame_state_offsets_valid) return false;
    void* gs = g_gamestate.load(std::memory_order_relaxed);
    void* idler = g_idler.load(std::memory_order_relaxed);
    if (!gs || !idler) return false;

    const int64_t gs_t = g_gamestate_qpc.load(std::memory_order_relaxed);
    const int64_t id_t = g_idler_qpc.load(std::memory_order_relaxed);
    if ((now_qpc - gs_t) > g_fresh_window_ticks || (now_qpc - id_t) > g_fresh_window_ticks) {
        return false;
    }

    const auto gs_addr = reinterpret_cast<uintptr_t>(gs);
    const auto id_addr = reinterpret_cast<uintptr_t>(idler);

    out.num_players = *reinterpret_cast<const volatile int32_t*>(gs_addr + g_off_gamestate_num_players);
    out.game_speed = *reinterpret_cast<const volatile int32_t*>(gs_addr + g_off_gamestate_speed);
    out.is_paused = (*reinterpret_cast<const volatile uint8_t*>(id_addr + g_off_idler_is_paused)) != 0;
    out.is_modal_blocked = (*reinterpret_cast<const volatile uint8_t*>(id_addr + g_off_idler_modal_paused)) != 0;

    // Zero-latency input check: any pending keyboard or mouse click yields immediately to UI!
    const DWORD qst = GetQueueStatus(QS_KEY | QS_MOUSEBUTTON);
    out.input_pending = ((qst & (QS_KEY | QS_MOUSEBUTTON)) != 0);
    return true;
}

uint64_t __fastcall detour_idler_idle(void* idler, uint8_t flag) {
    if (idler) {
        g_idler.store(idler, std::memory_order_relaxed);
        g_idler_qpc.store(profiling::TraceProfiler::qpc_now(), std::memory_order_relaxed);
    }
    return g_hook_idler_idle.unsafe_call<uint64_t>(idler, flag);
}

void __fastcall detour_update_speed_timer(void* gamestate, float dt) {
    if (gamestate) {
        g_gamestate.store(gamestate, std::memory_order_relaxed);
        g_gamestate_qpc.store(profiling::TraceProfiler::qpc_now(), std::memory_order_relaxed);
    }
    g_hook_update_speed_timer.unsafe_call<void>(gamestate, dt);
}

void __fastcall detour_tick_command_execute(void* cmd) {
    // Re-entrancy guard or pacing disabled -> pass through verbatim
    if (tl_in_tick_batch || !g_p3_cfg.enable_speed5_frame_pacing || g_p3_cfg.speed5_max_ticks_per_frame <= 1) {
        g_hook_tick_cmd_execute.unsafe_call<void>(cmd);
        return;
    }

    tl_in_tick_batch = true;
    auto& prof = profiling::TraceProfiler::instance();
    const double qpc_to_ms = 1000.0 / static_cast<double>(prof.qpc_frequency());
    const int64_t batch_t0 = profiling::TraceProfiler::qpc_now();

    int ticks_done = 0;
    while (true) {
        const uint64_t h_before = prof.hourly_seq();
        const uint64_t d_before = prof.daily_seq();

        g_hook_tick_cmd_execute.unsafe_call<void>(cmd);
        ++ticks_done;

        const uint64_t h_after = prof.hourly_seq();
        const uint64_t d_after = prof.daily_seq();
        const int64_t now = profiling::TraceProfiler::qpc_now();

        core::Speed5FrameState st{};
        if (!sample_live_frame_state(now, st)) {
            if(g_p3_cfg.speed5_budget_trial && h_after>h_before)trial.clean=false;
            break;
        }
        st.tick_advanced = (h_after > h_before);
        st.daily_occurred = (d_after > d_before);

        const double elapsed_ms = static_cast<double>(now - batch_t0) * qpc_to_ms;
        const double est_next_ms = prof.ema_hourly_ms();

        auto pacing=g_p3_cfg;
        if(g_p3_cfg.speed5_budget_trial){
            pacing.speed5_frame_budget_ms=trial.budget();
            if(!trial.winner && st.tick_advanced){
                const bool valid=st.num_players<=1 && st.game_speed==4 && !st.is_paused &&
                    !st.is_modal_blocked && !st.input_pending && h_after==h_before+1;
                record_trial(now,prof.qpc_frequency(),valid,st.daily_occurred);
            }
        }
        const auto dec = core::evaluate_speed5_next_tick(
            pacing, ticks_done, elapsed_ms, est_next_ms, st);

        if (!dec.should_continue) {
            if (ticks_done > 1) {
                switch (dec.reason) {
                case core::Speed5PacingDecision::StopReason::BudgetExceeded:
                    g_stat_stop_budget.fetch_add(1, std::memory_order_relaxed);
                    break;
                case core::Speed5PacingDecision::StopReason::DailyBoundary:
                    g_stat_stop_daily.fetch_add(1, std::memory_order_relaxed);
                    break;
                case core::Speed5PacingDecision::StopReason::InputPending:
                    g_stat_stop_input.fetch_add(1, std::memory_order_relaxed);
                    break;
                case core::Speed5PacingDecision::StopReason::PausedOrModal:
                    g_stat_stop_pause.fetch_add(1, std::memory_order_relaxed);
                    break;
                case core::Speed5PacingDecision::StopReason::MaxTicksReached:
                    g_stat_stop_max.fetch_add(1, std::memory_order_relaxed);
                    break;
                default:
                    break;
                }
            }
            break;
        }
    }

    if (ticks_done > 1) {
        g_stat_batches_total.fetch_add(1, std::memory_order_relaxed);
        g_stat_extra_ticks.fetch_add(static_cast<uint64_t>(ticks_done - 1), std::memory_order_relaxed);
    }
    tl_in_tick_batch = false;
}

void __fastcall detour_alert_manager_update(void* alert_mgr) {
    if (g_p3_cfg.speed5_alert_interval_ms > 0) {
        const int64_t now = profiling::TraceProfiler::qpc_now();
        core::Speed5FrameState st{};
        if (sample_live_frame_state(now, st) &&
            core::should_throttle_alert_update(g_p3_cfg, st, now, g_last_alert_qpc, g_alert_min_interval_qpc)) {
            g_stat_alerts_skip.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        g_last_alert_qpc = now;
    }

    g_stat_alerts_exec.fetch_add(1, std::memory_order_relaxed);
    g_hook_alert_update.unsafe_call<void>(alert_mgr);
}

// Pillar 3B: Overlap CStrategicAir::DailyUpdate (0xcb1100) || CStrategicNavy::DailyUpdate (0xf1c450).
// Both are verified RNG-free, scratch-free, PostCommand-free, with disjoint write-sets.
// We join NavyDaily strictly BEFORE detour_air_daily returns so the mid-DailyUpdate UI yield
// between AirDaily and NavyDaily observes a completely settled state!
void __fastcall detour_air_daily(void* air_mgr, void* arg2) {
    void* navy_mgr = nullptr;
    if (g_p3_cfg.enable_daily_dag_concurrency && g_navy_offset_valid && g_in_daily_update && g_daily_gamestate && g_dag_pool) {
        navy_mgr = *reinterpret_cast<void* const*>(
            reinterpret_cast<uintptr_t>(g_daily_gamestate) + g_off_gamestate_navy_mgr);
    }

    if (!navy_mgr) {
        g_hook_air_daily.unsafe_call<void>(air_mgr, arg2);
        return;
    }

    std::atomic<uint32_t> navy_done{ 0 };
    int64_t navy_dur_qpc = 0;

    const int64_t t_start = profiling::TraceProfiler::qpc_now();
    g_dag_pool->submit([navy_mgr, &navy_done, &navy_dur_qpc]() {
        const int64_t nt0 = profiling::TraceProfiler::qpc_now();
        g_hook_navy_daily.unsafe_call<void>(navy_mgr);
        navy_dur_qpc = profiling::TraceProfiler::qpc_now() - nt0;
        navy_done.store(1, std::memory_order_release);
        WakeByAddressAll(&navy_done);
    });

    // Main thread executes AirDaily concurrently!
    const int64_t at0 = profiling::TraceProfiler::qpc_now();
    g_hook_air_daily.unsafe_call<void>(air_mgr, arg2);
    const int64_t air_dur_qpc = profiling::TraceProfiler::qpc_now() - at0;

    // Strict barrier join before returning so DailyUpdate's mid-tick UI yield sees complete state
    uint32_t expected = 0;
    int spin = 0;
    while (navy_done.load(std::memory_order_acquire) == 0) {
        if (spin < 512) {
            _mm_pause();
            _mm_pause();
            ++spin;
        } else {
            WaitOnAddress(&navy_done, &expected, sizeof(expected), INFINITE);
        }
    }
    const int64_t combined_qpc = profiling::TraceProfiler::qpc_now() - t_start;
    const int64_t serial_qpc = air_dur_qpc + navy_dur_qpc;
    if (serial_qpc > combined_qpc) {
        g_stat_dag_saved_qpc.fetch_add(static_cast<uint64_t>(serial_qpc - combined_qpc), std::memory_order_relaxed);
    }
    g_stat_dag_overlaps.fetch_add(1, std::memory_order_relaxed);
    g_navy_dag_done_mgr = navy_mgr;
}

void __fastcall detour_navy_daily(void* navy_mgr) {
    if (g_in_daily_update && g_navy_dag_done_mgr != nullptr && g_navy_dag_done_mgr == navy_mgr) {
        g_navy_dag_done_mgr = nullptr;
        return;
    }
    g_hook_navy_daily.unsafe_call<void>(navy_mgr);
}

// Pillar 3C: Overhaul Mod Pure Read-Only Trigger Caches (Epoch-scoped to Supply/AI passes)
uint8_t __fastcall detour_decision_available(const void* decision, const int32_t* country_tag) {
    const uint64_t epoch = active_readonly_epoch();
    if (epoch != 0 && decision != nullptr && country_tag != nullptr) {
        const uint64_t key_a = reinterpret_cast<uintptr_t>(decision);
        const uint64_t key_b = static_cast<uint32_t>(*country_tag);
        uint8_t cached = 0;
        if (tl_decision_cache.lookup(epoch, key_a, key_b, cached)) {
            if ((++tl_dec_hits & 0x3FFu) == 0) {
                g_dec_hits.fetch_add(1024, std::memory_order_relaxed);
            }
            return cached;
        }
        const uint8_t res = g_hook_decision_avail.unsafe_call<uint8_t>(decision, country_tag);
        tl_decision_cache.store(epoch, key_a, key_b, res);
        if ((++tl_dec_misses & 0xFFu) == 0) {
            g_dec_misses.fetch_add(256, std::memory_order_relaxed);
        }
        return res;
    }
    if ((++tl_dec_bypass & 0x3FFu) == 0) {
        g_dec_bypass.fetch_add(1024, std::memory_order_relaxed);
    }
    return g_hook_decision_avail.unsafe_call<uint8_t>(decision, country_tag);
}

} // namespace

void phase3_on_hourly_update(void* gamestate) noexcept {
    if (gamestate) {
        g_gamestate.store(gamestate, std::memory_order_relaxed);
        g_gamestate_qpc.store(profiling::TraceProfiler::qpc_now(), std::memory_order_relaxed);
    }
}

void phase3_on_daily_update_begin(void* gamestate) noexcept {
    g_daily_gamestate = gamestate;
    g_navy_dag_done_mgr = nullptr;
    g_in_daily_update = (gamestate != nullptr);
}

void phase3_on_daily_update_end() noexcept {
    g_in_daily_update = false;
    g_navy_dag_done_mgr = nullptr;
    g_daily_gamestate = nullptr;
}

void install_phase3_hooks(
    const core::Config& cfg,
    const threading::CpuTopology& topo,
    bool mimalloc_active, const std::filesystem::path& out_dir) {

    g_p3_cfg = cfg.phase3;
    if(g_p3_cfg.speed5_budget_trial){
        trial_file=out_dir / "speed5_trial_v3.txt";
        std::ifstream saved(trial_file);
        int value=0;
        if(saved>>value && (value==60 || value==100))trial.winner=value;
        core::log_info("[SpeedTrial] starting={} saved_choice={} blocks=8 days/block=5",trial.budget(),trial.winner);
    }
    const int64_t freq = profiling::TraceProfiler::instance().qpc_frequency();
    g_fresh_window_ticks = freq * 2; // 2.0s liveness freshness window
    g_alert_min_interval_qpc = (freq * static_cast<int64_t>(cfg.phase3.speed5_alert_interval_ms)) / 1000;

    const auto exe_base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));

    auto try_hook = [&](const char* name, const char* sig, void* detour, SafetyHookInline& slot) {
        const auto m = core::scan_main_text_unique(sig);
        if (!m.is_unique()) {
            core::log_warn("[Phase3] AOB mismatch for {} (matches={}); skipping cleanly.", name, m.match_count);
            return false;
        }
        auto h = safetyhook::InlineHook::create(reinterpret_cast<void*>(m.address), detour);
        if (!h) {
            core::log_error("[Phase3] SafetyHook failed on {} @ RVA {:#x}; skipping.", name, m.address - exe_base);
            return false;
        }
        slot = std::move(*h);
        core::log_info("[Phase3] Hooked {} @ RVA {:#x}", name, m.address - exe_base);
        core::CrashGuard::instance().register_active_hook(std::string("Phase3:") + name);
        return true;
    };

    // Pillar 3A: Speed-5 Frame-Budget Tick Pacing & Alert Manager Throttling
    const bool need_frame_state =
        (cfg.phase3.enable_speed5_frame_pacing && cfg.phase3.speed5_max_ticks_per_frame > 1) ||
        (cfg.phase3.speed5_alert_interval_ms > 0);

    if (need_frame_state) {
        // Resolve ALL 4 frame-state struct offsets via Zydis BEFORE installing hooks (Pillar 4D)
        const auto m_idler = core::scan_main_text_unique(sigs::kCInGameIdlerIdle);
        const auto m_timer = core::scan_main_text_unique(sigs::kUpdateSpeedTimer);
        const auto m_tick  = core::scan_main_text_unique(sigs::kTickCommandExecute);

        if (m_idler.is_unique() && m_timer.is_unique() && m_tick.is_unique()) {
            const auto off_spd = core::OffsetResolver::extract_gamestate_speed_offset(
                reinterpret_cast<const uint8_t*>(m_timer.address), 0x80, m_timer.address);
            const auto off_np = core::OffsetResolver::extract_gamestate_num_players_offset(
                reinterpret_cast<const uint8_t*>(m_tick.address), 0x280, m_tick.address);
            const auto off_pause = core::OffsetResolver::extract_idler_pause_offsets(
                reinterpret_cast<const uint8_t*>(m_idler.address), 0x2600, m_idler.address, m_timer.address);

            if (off_spd && off_np && off_pause) {
                g_off_gamestate_speed = *off_spd;
                g_off_gamestate_num_players = *off_np;
                g_off_idler_is_paused = off_pause->is_paused;
                g_off_idler_modal_paused = off_pause->modal_paused;
                g_frame_state_offsets_valid = true;
                core::log_info(
                    "[OffsetResolver] Phase 3A offsets auto-resolved: GS.speed=+{:#x}, GS.num_players=+{:#x}, "
                    "Idler.is_paused=+{:#x}, Idler.modal_paused=+{:#x}",
                    g_off_gamestate_speed, g_off_gamestate_num_players,
                    g_off_idler_is_paused, g_off_idler_modal_paused);
            } else {
                core::log_warn(
                    "[OffsetResolver] Phase 3A offset verification failed (speed={}, num_players={}, pause={}); "
                    "safely skipping Speed-5 frame pacing & alert throttling.",
                    off_spd.has_value(), off_np.has_value(), off_pause.has_value());
            }
        }

        if (g_frame_state_offsets_valid) {
            const bool ok_idler = try_hook("CInGameIdler_Idle", sigs::kCInGameIdlerIdle,
                reinterpret_cast<void*>(&detour_idler_idle), g_hook_idler_idle);
            const bool ok_timer = try_hook("CGameState_UpdateSpeedTimer", sigs::kUpdateSpeedTimer,
                reinterpret_cast<void*>(&detour_update_speed_timer), g_hook_update_speed_timer);

            if (ok_idler && ok_timer) {
                if (cfg.phase3.enable_speed5_frame_pacing && cfg.phase3.speed5_max_ticks_per_frame > 1) {
                    if (try_hook("CTickCommand_Execute", sigs::kTickCommandExecute,
                        reinterpret_cast<void*>(&detour_tick_command_execute), g_hook_tick_cmd_execute)) {
                        core::log_info(
                            "[Phase3] Speed-5 Frame-Budget Pacing active (SP-only, budget={:.1f}ms, max_ticks={}, stop_on_daily={})",
                            g_p3_cfg.speed5_budget_trial ? double(trial.budget()) : cfg.phase3.speed5_frame_budget_ms,
                            cfg.phase3.speed5_max_ticks_per_frame,
                            cfg.phase3.stop_batch_on_daily);
                    }
                }
                if (cfg.phase3.speed5_alert_interval_ms > 0) {
                    if (try_hook("CAlertManager_Update", sigs::kAlertManagerUpdate,
                        reinterpret_cast<void*>(&detour_alert_manager_update), g_hook_alert_update)) {
                        core::log_info("[Phase3] Speed-5 Alert Throttling active (interval={}ms, instant on pause/input)",
                            cfg.phase3.speed5_alert_interval_ms);
                    }
                }
            }
        }
    }

    // Pillar 3B: Daily DAG Concurrency (AirDaily || NavyDaily)
    if (cfg.phase3.enable_daily_dag_concurrency) {
        const auto m_daily = core::scan_main_text_unique(sigs::kGameStateDailyUpdate);
        const auto m_navy  = core::scan_main_text_unique(sigs::kNavyDaily);
        if (m_daily.is_unique() && m_navy.is_unique()) {
            const auto off_navy = core::OffsetResolver::extract_gamestate_navy_mgr_offset(
                reinterpret_cast<const uint8_t*>(m_daily.address), 0x500, m_daily.address, m_navy.address);
            if (off_navy) {
                g_off_gamestate_navy_mgr = *off_navy;
                g_navy_offset_valid = true;
                core::log_info("[OffsetResolver] Phase 3B offset auto-resolved: GS.strategic_navy=+{:#x}",
                    g_off_gamestate_navy_mgr);
            } else {
                core::log_warn("[OffsetResolver] Failed to resolve GS.strategic_navy offset; skipping Daily DAG cleanly.");
            }
        }

        if (g_navy_offset_valid) {
            const bool ok_navy = try_hook("CStrategicNavy_DailyUpdate", sigs::kNavyDaily,
                reinterpret_cast<void*>(&detour_navy_daily), g_hook_navy_daily);
            if (ok_navy) {
                const bool ok_air = try_hook("CStrategicAir_DailyUpdate", sigs::kAirDaily,
                    reinterpret_cast<void*>(&detour_air_daily), g_hook_air_daily);
                if (ok_air) {
                    // Dedicated 1-worker DAG helper with spin=0 (0% idle CPU, wakes via WaitOnAddress in ~5us)
                    // and unpinned affinity so OS schedules it cleanly onto any non-main P-core/SMT slot during AirDaily.
                    g_dag_pool = std::make_unique<threading::WorkStealingPool>(
                        1u, topo.worker_cpus, 0u, false, mimalloc_active);
                    core::log_info("[Phase3] Daily DAG Concurrency active (AirDaily || NavyDaily, 1-worker DAG pool).");
                }
            }
        }
    }

    // Pillar 3C: Overhaul Mod Pure Read-Only Trigger Cache
    // Only hook CDecision::IsAvailable (empirically 87.0% hit rate with minimal bypass;
    // CFocusBranch::IsAllowed was audited and dropped due to 1.3M+ out-of-epoch bypasses and 0% hit rate).
    if (cfg.phase3.enable_mod_trigger_cache && (phase2_owns_supply_hook() || phase2_owns_ai_hook())) {
        try_hook("CDecision_IsAvailable", sigs::kDecisionAvailable,
            reinterpret_cast<void*>(&detour_decision_available), g_hook_decision_avail);
    }
}

void shutdown_phase3_hooks() {
    const double qpc_to_ms = 1000.0 / static_cast<double>(profiling::TraceProfiler::instance().qpc_frequency());
    const uint64_t batches = g_stat_batches_total.load(std::memory_order_relaxed);
    const uint64_t extra = g_stat_extra_ticks.load(std::memory_order_relaxed);
    const double avg_batch = batches > 0 ? (1.0 + static_cast<double>(extra) / static_cast<double>(batches)) : 1.0;

    const uint64_t dag_cnt = g_stat_dag_overlaps.load(std::memory_order_relaxed);
    const double dag_saved_ms = static_cast<double>(g_stat_dag_saved_qpc.load(std::memory_order_relaxed)) * qpc_to_ms;

    const uint64_t dh = g_dec_hits.load(std::memory_order_relaxed);
    const uint64_t dm = g_dec_misses.load(std::memory_order_relaxed);
    const uint64_t db = g_dec_bypass.load(std::memory_order_relaxed);
    const double d_pct = (dh + dm) > 0 ? (100.0 * static_cast<double>(dh) / static_cast<double>(dh + dm)) : 0.0;

    core::log_info(
        "[Phase3] Stats: FramePacing batches={} extra_ticks={} (avg={:.2f} ticks/batched-frame, "
        "stops: budget={} daily={} input={} pause={} max={}) | Alerts exec={} throttled={} | "
        "DailyDAG overlaps={} saved={:.2f}ms | DecisionAvail hits~={} misses~={} ({:.1f}%) bypass~={}",
        batches, extra, avg_batch,
        g_stat_stop_budget.load(std::memory_order_relaxed),
        g_stat_stop_daily.load(std::memory_order_relaxed),
        g_stat_stop_input.load(std::memory_order_relaxed),
        g_stat_stop_pause.load(std::memory_order_relaxed),
        g_stat_stop_max.load(std::memory_order_relaxed),
        g_stat_alerts_exec.load(std::memory_order_relaxed),
        g_stat_alerts_skip.load(std::memory_order_relaxed),
        dag_cnt, dag_saved_ms,
        dh, dm, d_pct, db);

    g_dag_pool.reset();
}

} // namespace hoi4mt::hooks
