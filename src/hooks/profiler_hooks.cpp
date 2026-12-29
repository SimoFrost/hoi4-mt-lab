#include "hooks/profiler_hooks.hpp"
#include "hooks/hook_manager.hpp"
#include "hooks/phase2_hooks.hpp"
#include "hooks/phase3_hooks.hpp"
#include "hooks/signatures.hpp"
#include "hooks/startup_vfs_hooks.hpp"
#include "core/aob_scanner.hpp"
#include "core/crash_guard.hpp"
#include "core/logger.hpp"
#include "profiling/trace_profiler.hpp"

#include <safetyhook.hpp>
#include <windows.h>
#include <psapi.h>
#pragma comment(lib, "psapi.lib")

#include <algorithm>
#include <array>
#include <atomic>
#include <vector>

namespace hoi4mt::hooks {

namespace {

SafetyHookInline g_hook_hourly_update;
SafetyHookInline g_hook_daily_update;
SafetyHookInline g_hook_scope_a_ctor;
SafetyHookInline g_hook_scope_a_dtor;
SafetyHookInline g_hook_scope_b_ctor;
SafetyHookInline g_hook_scope_b_dtor;

// Phase 2 fine-grained HourlyUpdate subsystem breakdown counters
enum BreakdownSlot : size_t {
    kSlotCombatCareer = 0,
    kSlotSupplyOrUnit10K,
    kSlotWeather,
    kSlotStrategicAir,
    kSlotStrategicNavy,
    kSlotCountryUpdates,
    kSlotSubC10400,
    kSlotFaction,
    kSlotAIUpdate,
    kSlotSub6DB740,
    kSlotTopLevelCount,
    // Deep X-ray internal sub-stage slots (not summed into top-level)
    kXRayComp1 = kSlotTopLevelCount,
    kXRayComp2,
    kXRayComp3,
    kXRayComp4,
    kXRayComp5,
    kXRayComp6,
    kXRayUnitsA,
    kXRayUnitsB,
    kXRaySupplyF4E170,
    kXRaySupplyF4E650,
    kXRaySupply12BFD80,
    kXRaySupply12B8A20,
    kSlotCount
};

struct BreakdownStat {
    const char* name = "";
    std::atomic<uint64_t> calls{ 0 };
    std::atomic<int64_t> total_qpc{ 0 };
    std::atomic<int64_t> max_qpc{ 0 };
};

std::array<BreakdownStat, kSlotCount> g_bd_stats;
std::array<SafetyHookInline, kSlotCount> g_bd_hooks;
bool g_bd_enabled = false;

inline void record_bd(BreakdownSlot slot, int64_t dt) noexcept {
    auto& st = g_bd_stats[slot];
    st.calls.fetch_add(1, std::memory_order_relaxed);
    st.total_qpc.fetch_add(dt, std::memory_order_relaxed);
    int64_t prev = st.max_qpc.load(std::memory_order_relaxed);
    while (dt > prev && !st.max_qpc.compare_exchange_weak(prev, dt, std::memory_order_relaxed)) {}
}

template <BreakdownSlot Slot>
uint64_t __fastcall detour_bd_1(uint64_t a1) {
    const int64_t t0 = profiling::TraceProfiler::qpc_now();
    const uint64_t r = g_bd_hooks[Slot].unsafe_call<uint64_t>(a1);
    const int64_t t1 = profiling::TraceProfiler::qpc_now();
    record_bd(Slot, t1 - t0);
    profiling::TraceProfiler::instance().record_scope(g_bd_stats[Slot].name, t0, t1);
    return r;
}

template <BreakdownSlot Slot>
uint64_t __fastcall detour_bd_2(uint64_t a1, uint64_t a2) {
    const int64_t t0 = profiling::TraceProfiler::qpc_now();
    const uint64_t r = g_bd_hooks[Slot].unsafe_call<uint64_t>(a1, a2);
    const int64_t t1 = profiling::TraceProfiler::qpc_now();
    record_bd(Slot, t1 - t0);
    profiling::TraceProfiler::instance().record_scope(g_bd_stats[Slot].name, t0, t1);
    return r;
}

template <BreakdownSlot Slot>
uint64_t __fastcall detour_bd_3(uint64_t a1, uint64_t a2, uint64_t a3) {
    const int64_t t0 = profiling::TraceProfiler::qpc_now();
    const uint64_t r = g_bd_hooks[Slot].unsafe_call<uint64_t>(a1, a2, a3);
    const int64_t t1 = profiling::TraceProfiler::qpc_now();
    record_bd(Slot, t1 - t0);
    profiling::TraceProfiler::instance().record_scope(g_bd_stats[Slot].name, t0, t1);
    return r;
}

template <BreakdownSlot Slot>
uint64_t __fastcall detour_bd_4(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4) {
    const int64_t t0 = profiling::TraceProfiler::qpc_now();
    const uint64_t r = g_bd_hooks[Slot].unsafe_call<uint64_t>(a1, a2, a3, a4);
    const int64_t t1 = profiling::TraceProfiler::qpc_now();
    record_bd(Slot, t1 - t0);
    return r;
}

template <BreakdownSlot Slot>
uint64_t __fastcall detour_bd_5(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    const int64_t t0 = profiling::TraceProfiler::qpc_now();
    const uint64_t r = g_bd_hooks[Slot].unsafe_call<uint64_t>(a1, a2, a3, a4, a5);
    const int64_t t1 = profiling::TraceProfiler::qpc_now();
    record_bd(Slot, t1 - t0);
    return r;
}

bool g_pin_main_thread = false;
uint32_t g_main_cpu = 0;
std::atomic<bool> g_main_pinned{ false };

struct ActiveScopeEntry {
    void* scope_obj = nullptr;
    const char* name = nullptr;
    int64_t start_qpc = 0;
};

constexpr size_t kMaxScopeDepth = 64;
thread_local ActiveScopeEntry tl_scope_stack[kMaxScopeDepth]{};
thread_local size_t tl_scope_depth = 0;

inline void push_scope(void* obj, const char* name) noexcept {
    if (!name || tl_scope_depth >= kMaxScopeDepth) return;
    tl_scope_stack[tl_scope_depth++] = ActiveScopeEntry{
        obj, name, profiling::TraceProfiler::qpc_now()
    };
}

inline void pop_scope(void* obj) noexcept {
    if (tl_scope_depth == 0) return;
    for (size_t i = tl_scope_depth; i-- > 0; ) {
        if (tl_scope_stack[i].scope_obj == obj) {
            const auto entry = tl_scope_stack[i];
            const int64_t end_qpc = profiling::TraceProfiler::qpc_now();
            // Shift down if out-of-order destruction occurred
            for (size_t j = i + 1; j < tl_scope_depth; ++j) {
                tl_scope_stack[j - 1] = tl_scope_stack[j];
            }
            --tl_scope_depth;
            profiling::TraceProfiler::instance().record_scope(entry.name, entry.start_qpc, end_qpc);
            return;
        }
    }
}

void __fastcall detour_hourly_update(void* gamestate) {
    // Reclaim Phase-0 Startup VFS IAT cache cleanly on the 1st simulation tick
    detach_startup_vfs_hooks();

    if (g_pin_main_thread && !g_main_pinned.exchange(true, std::memory_order_relaxed)) {
        const bool ok = threading::pin_thread_to_cpu(GetCurrentThread(), g_main_cpu);
        core::log_info("[Profiler] Pinned HOI4 main simulation thread (TID={}) to logical CPU {} (ok={})",
            GetCurrentThreadId(), g_main_cpu, ok);
    }

    phase3_on_hourly_update(gamestate);
    const int64_t t0 = profiling::TraceProfiler::qpc_now();
    g_hook_hourly_update.unsafe_call<void>(gamestate);
    const int64_t t1 = profiling::TraceProfiler::qpc_now();
    profiling::TraceProfiler::instance().record_hourly_tick(t0, t1);
    check_and_mark_stable_uptime();
}

uint64_t report_days=30;
bool memory_report=false;
void report_memory(uint64_t day) {
    PROCESS_MEMORY_COUNTERS_EX m{};
    if (!GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m),sizeof(m))) return;
    core::log_info("[Lab4.2] day={} working_set_MiB={} private_commit_MiB={} peak_working_set_MiB={} faults_total={}",
        day,m.WorkingSetSize>>20,m.PrivateUsage>>20,m.PeakWorkingSetSize>>20,m.PageFaultCount);
}
void report_window() {
    auto& p=profiling::TraceProfiler::instance();
    const auto d=p.daily_seq();
    if(memory_report && d && d%report_days==0) report_memory(d);
    if(!g_bd_enabled || !d || d%report_days) return;
    static uint64_t last_hour=0;
    static int64_t previous[kSlotCount]{};
    const auto current=p.hourly_seq();
    if(current<=last_hour) return;
    const double scale=1000.0 / static_cast<double>(p.qpc_frequency()) / static_cast<double>(current-last_hour);
    last_hour=current;
    for(size_t i=0;i<kSlotCount;++i){
        const auto t=g_bd_stats[i].total_qpc.load(std::memory_order_relaxed);
        if(i>=kSlotTopLevelCount && t==0)continue;
        core::log_info("[HourWindow] day={} {} ms/hour={:.4f}",d,g_bd_stats[i].name,static_cast<double>(t-previous[i])*scale);
        previous[i]=t;
    }
}

void __fastcall detour_daily_update(void* gamestate) {
    phase3_on_daily_update_begin(gamestate);
    const int64_t t0 = profiling::TraceProfiler::qpc_now();
    g_hook_daily_update.unsafe_call<void>(gamestate);
    const int64_t t1 = profiling::TraceProfiler::qpc_now();
    phase3_on_daily_update_end();
    profiling::TraceProfiler::instance().record_daily_tick(t0, t1);
    report_window();
}

void* __fastcall detour_scope_a_ctor(void* self, const char* name) {
    push_scope(self, name);
    return g_hook_scope_a_ctor.unsafe_call<void*>(self, name);
}

void __fastcall detour_scope_a_dtor(void* self) {
    g_hook_scope_a_dtor.unsafe_call<void>(self);
    pop_scope(self);
}

void* __fastcall detour_scope_b_ctor(void* self, void* parent, const char* name, int32_t depth) {
    push_scope(self, name);
    return g_hook_scope_b_ctor.unsafe_call<void*>(self, parent, name, depth);
}

void __fastcall detour_scope_b_dtor(void* self) {
    g_hook_scope_b_dtor.unsafe_call<void>(self);
    pop_scope(self);
}

} // namespace

void install_profiler_hooks(const core::Config& cfg, const threading::CpuTopology& topo) {
    memory_report=cfg.profiling.enable_tick_metrics;
    report_days=std::max<uint64_t>(1,cfg.profiling.summary_log_interval_days);
    g_pin_main_thread = cfg.threading.enable_topology_affinity && cfg.threading.pin_main_thread;
    g_main_cpu = topo.main_thread_cpu;

    const auto exe_base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));

    auto try_hook = [&](const char* name, const char* sig, void* detour, SafetyHookInline& slot) {
        const auto m = core::scan_main_text_unique(sig);
        if (!m.is_unique()) {
            core::log_warn("[Profiler] AOB mismatch for {} (matches={}); skipping cleanly.", name, m.match_count);
            return false;
        }
        auto h = safetyhook::InlineHook::create(reinterpret_cast<void*>(m.address), detour);
        if (!h) {
            core::log_error("[Profiler] SafetyHook failed on {} @ RVA {:#x}; skipping.", name, m.address - exe_base);
            return false;
        }
        slot = std::move(*h);
        core::log_info("[Profiler] Hooked {} @ RVA {:#x}", name, m.address - exe_base);
        core::CrashGuard::instance().register_active_hook(std::string("Profiler:") + name);
        return true;
    };

    // Always hook HourlyUpdate/DailyUpdate if tick metrics, hybrid spin-wait, main-thread pinning, or Phase 3 is enabled.
    if (cfg.profiling.enable_tick_metrics || cfg.profiling.enable_scope_trace ||
        cfg.threading.enable_hybrid_spin_wait || g_pin_main_thread ||
        cfg.phase3.enable_speed5_frame_pacing || cfg.phase3.enable_daily_dag_concurrency) {
        try_hook("CGameState_HourlyUpdate", sigs::kGameStateHourlyUpdate,
            reinterpret_cast<void*>(&detour_hourly_update), g_hook_hourly_update);
        try_hook("CGameState_DailyUpdate", sigs::kGameStateDailyUpdate,
            reinterpret_cast<void*>(&detour_daily_update), g_hook_daily_update);
    }

    if (cfg.profiling.enable_scope_trace) {
        try_hook("ProfilerScopeA_ctor", sigs::kProfilerScopeACtor,
            reinterpret_cast<void*>(&detour_scope_a_ctor), g_hook_scope_a_ctor);
        try_hook("ProfilerScopeA_dtor", sigs::kProfilerScopeADtor,
            reinterpret_cast<void*>(&detour_scope_a_dtor), g_hook_scope_a_dtor);
        try_hook("ProfilerScopeB_ctor", sigs::kProfilerScopeBCtor,
            reinterpret_cast<void*>(&detour_scope_b_ctor), g_hook_scope_b_ctor);
        try_hook("ProfilerScopeB_dtor", sigs::kProfilerScopeBDtor,
            reinterpret_cast<void*>(&detour_scope_b_dtor), g_hook_scope_b_dtor);
    }
    if (cfg.profiling.enable_hourly_breakdown) {
        g_bd_enabled = true;
        report_days=static_cast<uint64_t>(cfg.profiling.summary_log_interval_days);
        g_bd_stats[kSlotCombatCareer].name = "Hourly::CombatCareer_0xf93c90";
        g_bd_stats[kSlotSupplyOrUnit10K].name = "Hourly::Sub10K_16PFor_0xf4f230";
        g_bd_stats[kSlotWeather].name = "Hourly::Weather_0xfa4720";
        g_bd_stats[kSlotStrategicAir].name = "Hourly::StrategicAir_0xcb8d10";
        g_bd_stats[kSlotStrategicNavy].name = "Hourly::StrategicNavy_0xf20b00";
        g_bd_stats[kSlotCountryUpdates].name = "Hourly::DoCountryHourlyUpdates_0x1eebb0";
        g_bd_stats[kSlotSubC10400].name = "Hourly::SerialSub_0xc10400";
        g_bd_stats[kSlotFaction].name = "Hourly::Faction_0xe02ee0";
        g_bd_stats[kSlotAIUpdate].name = "Hourly::AIUpdate_0x1ee730";
        g_bd_stats[kSlotSub6DB740].name = "Hourly::SerialSub_0x6db740";

        try_hook(g_bd_stats[kSlotCombatCareer].name, sigs::kHourlyCombatCareer,
            reinterpret_cast<void*>(&detour_bd_1<kSlotCombatCareer>), g_bd_hooks[kSlotCombatCareer]);
        if (!phase2_owns_supply_hook()) {
            try_hook(g_bd_stats[kSlotSupplyOrUnit10K].name, sigs::kHourlySupplyOrUnit10K,
                reinterpret_cast<void*>(&detour_bd_2<kSlotSupplyOrUnit10K>), g_bd_hooks[kSlotSupplyOrUnit10K]);
        }
        try_hook(g_bd_stats[kSlotWeather].name, sigs::kHourlyWeather,
            reinterpret_cast<void*>(&detour_bd_2<kSlotWeather>), g_bd_hooks[kSlotWeather]);
        try_hook(g_bd_stats[kSlotStrategicAir].name, sigs::kHourlyStrategicAir,
            reinterpret_cast<void*>(&detour_bd_2<kSlotStrategicAir>), g_bd_hooks[kSlotStrategicAir]);
        try_hook(g_bd_stats[kSlotStrategicNavy].name, sigs::kHourlyStrategicNavy,
            reinterpret_cast<void*>(&detour_bd_1<kSlotStrategicNavy>), g_bd_hooks[kSlotStrategicNavy]);
        try_hook(g_bd_stats[kSlotCountryUpdates].name, sigs::kHourlyCountryUpdates,
            reinterpret_cast<void*>(&detour_bd_2<kSlotCountryUpdates>), g_bd_hooks[kSlotCountryUpdates]);
        try_hook(g_bd_stats[kSlotSubC10400].name, sigs::kHourlySubC10400,
            reinterpret_cast<void*>(&detour_bd_1<kSlotSubC10400>), g_bd_hooks[kSlotSubC10400]);
        try_hook(g_bd_stats[kSlotFaction].name, sigs::kHourlyFaction,
            reinterpret_cast<void*>(&detour_bd_1<kSlotFaction>), g_bd_hooks[kSlotFaction]);
        if (!phase2_owns_ai_hook()) {
            try_hook(g_bd_stats[kSlotAIUpdate].name, sigs::kHourlyAIUpdate,
                reinterpret_cast<void*>(&detour_bd_2<kSlotAIUpdate>), g_bd_hooks[kSlotAIUpdate]);
        }
        try_hook(g_bd_stats[kSlotSub6DB740].name, sigs::kHourlySub6DB740,
            reinterpret_cast<void*>(&detour_bd_3<kSlotSub6DB740>), g_bd_hooks[kSlotSub6DB740]);

        // Deep X-Ray sub-stage hooks
        g_bd_stats[kXRayComp1].name = "XRay::Comp1_0x7472d0";
        g_bd_stats[kXRayComp2].name = "XRay::Comp2_0x746b60";
        g_bd_stats[kXRayComp3].name = "XRay::Comp3_0xf8ce90";
        g_bd_stats[kXRayComp4].name = "XRay::Comp4_0xedfad0";
        g_bd_stats[kXRayComp5].name = "XRay::Comp5_0x7622c0";
        g_bd_stats[kXRayComp6].name = "XRay::Comp6_0x746c50";
        g_bd_stats[kXRayUnitsA].name = "XRay::UnitsA_0x7612e0";
        g_bd_stats[kXRayUnitsB].name = "XRay::UnitsB_0x1184710";
        g_bd_stats[kXRaySupplyF4E170].name = "XRay::Supply_0xf4e170";
        g_bd_stats[kXRaySupplyF4E650].name = "XRay::Supply_0xf4e650";
        g_bd_stats[kXRaySupply12BFD80].name = "XRay::Supply_0x12bfd80";
        g_bd_stats[kXRaySupply12B8A20].name = "XRay::Supply_0x12b8a20";

        // Keep the top-level and SupplyStage probes. Full XRay costs millions of shared counter updates.
        if(!cfg.profiling.enable_scope_trace) {
            core::log_info("[ProfileLite] top-level and supply stages active; deep XRay off");
            return;
        }
        try_hook(g_bd_stats[kXRayComp1].name, sigs::kComp1_7472d0, reinterpret_cast<void*>(&detour_bd_1<kXRayComp1>), g_bd_hooks[kXRayComp1]);
        try_hook(g_bd_stats[kXRayComp2].name, sigs::kComp2_746b60, reinterpret_cast<void*>(&detour_bd_1<kXRayComp2>), g_bd_hooks[kXRayComp2]);
        try_hook(g_bd_stats[kXRayComp3].name, sigs::kComp3_f8ce90, reinterpret_cast<void*>(&detour_bd_1<kXRayComp3>), g_bd_hooks[kXRayComp3]);
        try_hook(g_bd_stats[kXRayComp4].name, sigs::kComp4_edfad0, reinterpret_cast<void*>(&detour_bd_1<kXRayComp4>), g_bd_hooks[kXRayComp4]);
        try_hook(g_bd_stats[kXRayComp5].name, sigs::kComp5_7622c0, reinterpret_cast<void*>(&detour_bd_1<kXRayComp5>), g_bd_hooks[kXRayComp5]);
        try_hook(g_bd_stats[kXRayComp6].name, sigs::kComp6_746c50, reinterpret_cast<void*>(&detour_bd_1<kXRayComp6>), g_bd_hooks[kXRayComp6]);
        try_hook(g_bd_stats[kXRayUnitsA].name, sigs::kUnitsA_7612e0, reinterpret_cast<void*>(&detour_bd_1<kXRayUnitsA>), g_bd_hooks[kXRayUnitsA]);
        try_hook(g_bd_stats[kXRayUnitsB].name, sigs::kUnitsB_1184710, reinterpret_cast<void*>(&detour_bd_1<kXRayUnitsB>), g_bd_hooks[kXRayUnitsB]);
        try_hook(g_bd_stats[kXRaySupplyF4E170].name, sigs::kSupply_f4e170, reinterpret_cast<void*>(&detour_bd_4<kXRaySupplyF4E170>), g_bd_hooks[kXRaySupplyF4E170]);
        try_hook(g_bd_stats[kXRaySupplyF4E650].name, sigs::kSupply_f4e650, reinterpret_cast<void*>(&detour_bd_5<kXRaySupplyF4E650>), g_bd_hooks[kXRaySupplyF4E650]);
        try_hook(g_bd_stats[kXRaySupply12BFD80].name, sigs::kSupply_12bfd80, reinterpret_cast<void*>(&detour_bd_2<kXRaySupply12BFD80>), g_bd_hooks[kXRaySupply12BFD80]);
        try_hook(g_bd_stats[kXRaySupply12B8A20].name, sigs::kSupply_12b8a20, reinterpret_cast<void*>(&detour_bd_3<kXRaySupply12B8A20>), g_bd_hooks[kXRaySupply12B8A20]);
    }
}

void record_breakdown_external(size_t slot_index, int64_t dt_qpc) noexcept {
    if (!g_bd_enabled || slot_index >= kSlotCount) return;
    record_bd(static_cast<BreakdownSlot>(slot_index), dt_qpc);
}

void shutdown_profiler_hooks() {
    if (g_bd_enabled) {
        const double freq_ms = static_cast<double>(profiling::TraceProfiler::instance().qpc_frequency()) / 1000.0;
        std::vector<size_t> order;
        order.reserve(kSlotTopLevelCount);
        for (size_t i = 0; i < kSlotTopLevelCount; ++i) order.push_back(i);
        std::sort(order.begin(), order.end(), [](size_t a, size_t b) {
            return g_bd_stats[a].total_qpc.load() > g_bd_stats[b].total_qpc.load();
        });
        core::log_info("=== HOURLY SUBSYSTEM BREAKDOWN ===");
        double sum_avg = 0.0;
        const uint64_t hours = std::max<uint64_t>(1, g_bd_stats[kSlotCountryUpdates].calls.load());
        for (size_t idx : order) {
            const auto calls = g_bd_stats[idx].calls.load();
            if (calls == 0) continue;
            const double total_ms = static_cast<double>(g_bd_stats[idx].total_qpc.load()) / freq_ms;
            const double avg_ms = total_ms / static_cast<double>(calls);
            const double max_ms = static_cast<double>(g_bd_stats[idx].max_qpc.load()) / freq_ms;
            sum_avg += avg_ms;
            core::log_info("  {:42s} calls={:5} total={:8.2f}ms avg={:6.3f}ms max={:7.3f}ms",
                g_bd_stats[idx].name, calls, total_ms, avg_ms, max_ms);
        }
        core::log_info("  Sum of measured top-level avg/hour = {:.3f}ms", sum_avg);

        std::vector<size_t> xorder;
        for (size_t i = kSlotTopLevelCount; i < kSlotCount; ++i) xorder.push_back(i);
        std::sort(xorder.begin(), xorder.end(), [](size_t a, size_t b) {
            return g_bd_stats[a].total_qpc.load() > g_bd_stats[b].total_qpc.load();
        });
        core::log_info("=== PHASE 2 DEEP X-RAY BREAKDOWN (hours={}) ===", hours);
        for (size_t idx : xorder) {
            const auto calls = g_bd_stats[idx].calls.load();
            if (calls == 0) continue;
            const double total_ms = static_cast<double>(g_bd_stats[idx].total_qpc.load()) / freq_ms;
            const double per_hour = total_ms / static_cast<double>(hours);
            const double avg_call = total_ms / static_cast<double>(calls);
            const double max_ms = static_cast<double>(g_bd_stats[idx].max_qpc.load()) / freq_ms;
            core::log_info("  {:30s} calls={:7} total={:8.2f}ms per_hr={:6.3f}ms avg={:6.4f}ms max={:7.3f}ms",
                g_bd_stats[idx].name, calls, total_ms, per_hour, avg_call, max_ms);
        }
    }
    // Keep trampolines alive during process teardown so concurrent threads never jump into freed memory.
}

} // namespace hoi4mt::hooks
