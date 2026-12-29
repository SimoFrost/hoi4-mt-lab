#include "hooks/phase2_hooks.hpp"
#include "hooks/profiler_hooks.hpp"
#include "hooks/signatures.hpp"
#include "core/aob_scanner.hpp"
#include "core/crash_guard.hpp"
#include "core/logger.hpp"
#include "core/phase2_caches.hpp"
#include "profiling/trace_profiler.hpp"

#include <safetyhook.hpp>
#include <windows.h>
#include "hooks/supply_probe.hpp"
#include "core/gpu_lpt.hpp"
#include "core/lab4.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <numeric>
#include <vector>

namespace hoi4mt::hooks {

namespace {

// Clausewitz CPdxArray<T*> layout verified in CGameState::HourlyUpdate (0x1f59d7..0x1f5a8e):
//   +0x00: T** data
//   +0x08: int32_t capacity
//   +0x0C: int32_t size
struct CPdxPtrArray {
    void** data;
    int32_t capacity;
    int32_t size;
};

static_assert(offsetof(CPdxPtrArray, size) == 0x0C);

SafetyHookInline g_hook_supply_update;
SafetyHookInline g_hook_ai_update;
SafetyHookInline g_hook_aicore_update_parallel;
SafetyHookInline g_hook_adjacency_check;

core::Phase2Config g_p2_cfg{};
bool g_readonly_epoch_enabled = false;
bool g_breakdown_active = false;
bool g_owns_supply = false;
bool g_owns_ai = false;
core::GpuLpt g_lpt;

// Read-only phase epoch state:
// - g_next_epoch monotonically increases for every Supply/AI pass (never repeats).
// - g_active_readonly_epoch == 0 outside Supply/AI -> caching completely bypassed (zero stale risk!).
alignas(64) std::atomic<uint64_t> g_next_epoch{ 1 };
alignas(64) std::atomic<uint64_t> g_active_readonly_epoch{ 0 };

struct ScopedReadOnlyEpoch {
    uint64_t prev_epoch = 0;
    bool active = false;

    explicit ScopedReadOnlyEpoch(bool enable) noexcept {
        if (!enable) return;
        const uint64_t fresh = g_next_epoch.fetch_add(1, std::memory_order_relaxed);
        prev_epoch = g_active_readonly_epoch.exchange(fresh, std::memory_order_release);
        active = true;
    }
    ~ScopedReadOnlyEpoch() noexcept {
        if (active) {
            g_active_readonly_epoch.store(prev_epoch, std::memory_order_release);
        }
    }
};

// Thread-local zero-lock cache (4096 slots -> 96 KB per thread, fits easily in L2 cache!)
thread_local core::DirectMappedEpochCache<int32_t, 4096> tl_adj_cache;

// Lock-free EMA table mapping CAICore* -> smoothed QPC duration
core::AtomicEmaTable<4096> g_ai_ema;

// Telemetry counters (padded & batched via thread_local to ensure ZERO false-sharing across cores!)
alignas(64) std::atomic<uint64_t> g_adj_hits{ 0 };
alignas(64) std::atomic<uint64_t> g_adj_misses{ 0 };
alignas(64) std::atomic<uint64_t> g_adj_bypass{ 0 };
alignas(64) std::atomic<uint64_t> g_ai_lpt_sorts{ 0 };
alignas(64) std::atomic<uint64_t> g_ai_ema_samples{ 0 };

thread_local uint64_t tl_adj_hits = 0;
thread_local uint64_t tl_adj_misses = 0;
thread_local uint64_t tl_adj_bypass = 0;
thread_local uint64_t tl_ema_samples = 0;

// Scratch buffers owned by main thread inside ai_update (zero allocations per hour)
std::vector<void*> g_ai_saved_order;
std::vector<std::pair<uint64_t, uint32_t>> g_ai_sort_keys;

uint64_t __fastcall detour_supply_update(uint64_t a1, uint64_t a2) {
    if(g_breakdown_active)supply_window.begin(supply_clock());
    const int64_t t0 = g_breakdown_active ? profiling::TraceProfiler::qpc_now() : 0;
    uint64_t ret = 0;
    {
        ScopedReadOnlyEpoch guard(g_readonly_epoch_enabled);
        ret = g_hook_supply_update.unsafe_call<uint64_t>(a1, a2);
    }
    if (g_breakdown_active) {
        const int64_t t1 = profiling::TraceProfiler::qpc_now();
        record_breakdown_external(1 /* kSlotSupplyOrUnit10K */, t1 - t0);
        if(supply_window.end(supply_clock()))report_supply();
    }
    return ret;
}

uint64_t __fastcall detour_ai_update(uint64_t gamestate, CPdxPtrArray* ai_cores) {
    const int64_t t0 = g_breakdown_active ? profiling::TraceProfiler::qpc_now() : 0;

    bool reordered = false;
    if (g_p2_cfg.enable_ai_lpt_scheduling && ai_cores && ai_cores->data && ai_cores->size > 2 && ai_cores->size <= 8192) {
        const int32_t n = ai_cores->size;
        g_ai_saved_order.assign(ai_cores->data, ai_cores->data + n);
        g_ai_sort_keys.resize(static_cast<size_t>(n));

        bool has_nonzero_ema = false;
        for (int32_t i = 0; i < n; ++i) {
            const uint64_t cost = g_ai_ema.get(reinterpret_cast<uintptr_t>(g_ai_saved_order[static_cast<size_t>(i)]));
            if (cost > 0) has_nonzero_ema = true;
            g_ai_sort_keys[static_cast<size_t>(i)] = { cost, static_cast<uint32_t>(i) };
        }

        if (has_nonzero_ema) {
            // Deterministic LPT sort: largest historical EMA cost first; ties broken by original index!
            const bool was_failed=g_lpt.failed;
            const bool accelerated=g_lpt.dispatch(g_ai_sort_keys);
            if(!was_failed && g_lpt.failed) core::log_warn("[LPT] GPU unavailable or invalid result, CPU fallback");
            if(accelerated && g_lpt.gpu==1) core::log_info("[LPT] GPU active on {}",g_lpt.name);
            static thread_local uint64_t packed[4096];
            const bool compact = !accelerated && g_p2_cfg.compact_lpt && n < 4096 &&
                core::compact_order(g_ai_sort_keys,packed);
            if(!accelerated && !compact) std::sort(g_ai_sort_keys.begin(), g_ai_sort_keys.end(), [](const auto& a, const auto& b) {
                if (a.first != b.first) return a.first > b.first;
                return a.second < b.second;
            });
            for (int32_t i = 0; i < n; ++i) {
                ai_cores->data[i] = g_ai_saved_order[accelerated ? g_lpt.order[i] : compact ? core::compact_index(packed[i]) : g_ai_sort_keys[static_cast<size_t>(i)].second];
            }
            reordered = true;
            auto count=g_ai_lpt_sorts.fetch_add(1, std::memory_order_relaxed)+1;
            if(count==1 || count%720==0)
                core::log_info("[LPT] CPU={} GPU={} max_tasks={} threshold={}",g_lpt.cpu,g_lpt.gpu,g_lpt.max_n,core::GpuLpt::threshold);
        }
    }

    uint64_t ret = 0;
    {
        ScopedReadOnlyEpoch guard(g_readonly_epoch_enabled);
        ret = g_hook_ai_update.unsafe_call<uint64_t>(gamestate, ai_cores);
    }

    // Restore original array order verbatim so downstream callers see bit-identical order
    if (reordered && ai_cores && ai_cores->data && ai_cores->size == static_cast<int32_t>(g_ai_saved_order.size())) {
        std::copy(g_ai_saved_order.begin(), g_ai_saved_order.end(), ai_cores->data);
    }

    if (g_breakdown_active) {
        const int64_t t1 = profiling::TraceProfiler::qpc_now();
        record_breakdown_external(8 /* kSlotAIUpdate */, t1 - t0);
    }
    return ret;
}

void __fastcall detour_aicore_update_parallel(void* ai_core) {
    const int64_t t0 = profiling::TraceProfiler::qpc_now();
    g_hook_aicore_update_parallel.unsafe_call<void>(ai_core);
    const int64_t dt = profiling::TraceProfiler::qpc_now() - t0;
    if (ai_core && dt > 0) {
        g_ai_ema.update(reinterpret_cast<uintptr_t>(ai_core), static_cast<uint64_t>(dt));
        if ((++tl_ema_samples & 0xFFu) == 0) {
            g_ai_ema_samples.fetch_add(256, std::memory_order_relaxed);
        }
    }
}

int32_t __fastcall detour_adjacency_check(const void* rule, const int32_t* country_tag, void* out_reason) {
    const uint64_t epoch = g_active_readonly_epoch.load(std::memory_order_acquire);
    if (epoch != 0 && out_reason == nullptr && rule != nullptr && country_tag != nullptr) {
        const uint64_t key_a = reinterpret_cast<uintptr_t>(rule);
        const uint64_t key_b = static_cast<uint32_t>(*country_tag);
        int32_t cached = 0;
        if (tl_adj_cache.lookup(epoch, key_a, key_b, cached)) {
            if ((++tl_adj_hits & 0xFFFu) == 0) {
                g_adj_hits.fetch_add(4096, std::memory_order_relaxed);
            }
            return cached;
        }
        const int32_t res = g_hook_adjacency_check.unsafe_call<int32_t>(rule, country_tag, out_reason);
        tl_adj_cache.store(epoch, key_a, key_b, res);
        if ((++tl_adj_misses & 0x3FFu) == 0) {
            g_adj_misses.fetch_add(1024, std::memory_order_relaxed);
        }
        return res;
    }

    if ((++tl_adj_bypass & 0xFFFu) == 0) {
        g_adj_bypass.fetch_add(4096, std::memory_order_relaxed);
    }
    return g_hook_adjacency_check.unsafe_call<int32_t>(rule, country_tag, out_reason);
}

} // namespace

bool phase2_owns_supply_hook() noexcept { return g_owns_supply; }
bool phase2_owns_ai_hook() noexcept { return g_owns_ai; }
uint64_t active_readonly_epoch() noexcept {
    return g_active_readonly_epoch.load(std::memory_order_acquire);
}

void install_phase2_hooks(const core::Config& cfg) {
    g_p2_cfg = cfg.phase2;
    core::log_info("[LPT] Rust/OpenCL bridge v1 threshold={}",core::GpuLpt::threshold);
    g_readonly_epoch_enabled = cfg.phase2.enable_readonly_trigger_cache || cfg.phase3.enable_mod_trigger_cache;
    g_breakdown_active = cfg.profiling.enable_hourly_breakdown;
    core::log_info("[SupplyProbe v2] enabled={} pacing=upstream-EMA",g_breakdown_active);
    g_owns_supply = false;
    g_owns_ai = false;

    const auto exe_base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));

    auto try_hook = [&](const char* name, const char* sig, void* detour, SafetyHookInline& slot) {
        const auto m = core::scan_main_text_unique(sig);
        if (!m.is_unique()) {
            core::log_warn("[Phase2] AOB mismatch for {} (matches={}); skipping cleanly.", name, m.match_count);
            return false;
        }
        auto h = safetyhook::InlineHook::create(reinterpret_cast<void*>(m.address), detour);
        if (!h) {
            core::log_error("[Phase2] SafetyHook failed on {} @ RVA {:#x}; skipping.", name, m.address - exe_base);
            return false;
        }
        slot = std::move(*h);
        core::log_info("[Phase2] Hooked {} @ RVA {:#x}", name, m.address - exe_base);
        core::CrashGuard::instance().register_active_hook(std::string("Phase2:") + name);
        return true;
    };

    const bool need_supply = g_readonly_epoch_enabled;
    const bool need_ai = g_readonly_epoch_enabled || cfg.phase2.enable_ai_lpt_scheduling;

    if (need_supply) {
        g_owns_supply = try_hook("CSupplySystem_UpdateSupply", sigs::kHourlySupplyOrUnit10K,
            reinterpret_cast<void*>(&detour_supply_update), g_hook_supply_update);
    }

    if (need_ai) {
        g_owns_ai = try_hook("CGameState_AIUpdate", sigs::kHourlyAIUpdate,
            reinterpret_cast<void*>(&detour_ai_update), g_hook_ai_update);
    }

    if (cfg.phase2.enable_ai_lpt_scheduling && g_owns_ai) {
        try_hook("CAICore_UpdateParallel", sigs::kAICoreUpdateParallel,
            reinterpret_cast<void*>(&detour_aicore_update_parallel), g_hook_aicore_update_parallel);
    }

    if (cfg.phase2.enable_readonly_trigger_cache && (g_owns_supply || g_owns_ai)) {
        // Only hook CAdjacencyRule_Check (empirically ~89.5% hit rate across 300k+ calls during Supply/AI).
        try_hook("CAdjacencyRule_Check", sigs::kAdjacencyCheck,
            reinterpret_cast<void*>(&detour_adjacency_check), g_hook_adjacency_check);
    }
}

void shutdown_phase2_hooks() {
    const uint64_t ah = g_adj_hits.load(std::memory_order_relaxed);
    const uint64_t am = g_adj_misses.load(std::memory_order_relaxed);
    const uint64_t ab = g_adj_bypass.load(std::memory_order_relaxed);
    const double adj_pct = (ah + am) > 0 ? (100.0 * static_cast<double>(ah) / static_cast<double>(ah + am)) : 0.0;

    core::log_info(
        "[Phase2] Stats: AdjacencyCache hits~={} misses~={} ({:.1f}% hit) bypass~={} | "
        "AI_LPT sorts={} ema_samples~={}",
        ah, am, adj_pct, ab,
        g_ai_lpt_sorts.load(std::memory_order_relaxed),
        g_ai_ema_samples.load(std::memory_order_relaxed));
}

} // namespace hoi4mt::hooks
