#include "hooks/scheduler_hooks.hpp"
#include "core/lab4.hpp"
#include "core/supply_split.hpp"
#include "hooks/signatures.hpp"
#include "core/aob_scanner.hpp"
#include "core/crash_guard.hpp"
#include "core/logger.hpp"
#include "core/offset_resolver.hpp"
#include "profiling/trace_profiler.hpp"

#include <mimalloc.h>
#include <safetyhook.hpp>
#include <windows.h>
#include "hooks/supply_probe.hpp"
#include <immintrin.h>
#include <intrin.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

namespace hoi4mt::hooks {

namespace {

struct CPdxParallelForDescriptor {
    void* task_system;   // +0x00
    int32_t priority;    // +0x08
    int32_t begin;       // +0x0C
    int32_t end;         // +0x10
    int32_t max_threads; // +0x14
    int32_t chunk_size;  // +0x18
    int32_t job_type;    // +0x1C (0=static, 1=balanced/3, 2=fine(1), 3=serial)
};

static_assert(offsetof(CPdxParallelForDescriptor, chunk_size) == 0x18);
static_assert(offsetof(CPdxParallelForDescriptor, job_type) == 0x1C);

SafetyHookInline g_hook_get_core_count;
SafetyHookInline g_hook_worker_entry;
SafetyHookInline g_hook_pfor_desc_ctor;
SafetyHookInline g_hook_wake_workers;
SafetyHookInline g_hook_worker_sleep;

core::ThreadingConfig g_cfg{};
core::Phase2Config g_p2_cfg{};
threading::CpuTopology g_topo{};
uint32_t g_target_total_threads = 8;
int64_t g_spin_ticks = 0;
int64_t g_active_window_ticks = 0;

std::unique_ptr<threading::WorkStealingPool> g_unified_pool;

alignas(64) std::atomic<uint64_t> g_stat_pfor_reshaped{ 0 };
alignas(64) std::atomic<uint64_t> g_stat_pfor_balanced_reshaped{ 0 };
alignas(64) std::atomic<uint64_t> g_stat_pfor_fine_batched{ 0 };
alignas(64) std::atomic<uint64_t> g_stat_pfor_tiny_serial{ 0 };
alignas(64) std::atomic<uint64_t> g_stat_spin_hits{ 0 };
alignas(64) std::atomic<uint64_t> g_stat_kernel_sleeps{ 0 };

thread_local uint64_t tl_spin_hits = 0;
thread_local uint64_t tl_kernel_sleeps = 0;

inline void add_spin_hit() noexcept {
    if ((++tl_spin_hits & 0xFFFu) == 0) {
        g_stat_spin_hits.fetch_add(4096, std::memory_order_relaxed);
    }
}

inline void add_kernel_sleep() noexcept {
    if ((++tl_kernel_sleeps & 0xFFFu) == 0) {
        g_stat_kernel_sleeps.fetch_add(4096, std::memory_order_relaxed);
    }
}

bool g_mimalloc_active = false;
bool g_pfor_xray_enabled = false;
uintptr_t g_exe_base = 0;

// Pillar 4D: Auto-resolved via Zydis at startup (zero hardcoded offsets!)
uintptr_t g_off_worker_index = 0;
uintptr_t g_off_worker_priority = 0;
bool g_worker_offsets_valid = false;
uintptr_t g_off_wake_signal_state = 0;
bool g_wake_state_offset_valid = false;

struct PForSiteStat {
    uint32_t caller_rva = 0;
    int32_t job_type = 0;
    uint64_t calls = 0;
    uint64_t sum_count = 0;
    int32_t min_count = INT32_MAX;
    int32_t max_count = 0;
};
constexpr size_t kMaxPForSites = 128;
std::array<PForSiteStat, kMaxPForSites> g_pfor_sites{};
std::atomic<size_t> g_pfor_site_count{ 0 };
std::mutex g_pfor_site_mu;

void record_pfor_site(uint32_t rva, int32_t job_type, int32_t count) {
    std::lock_guard lock(g_pfor_site_mu);
    const size_t n = g_pfor_site_count.load(std::memory_order_relaxed);
    for (size_t i = 0; i < n; ++i) {
        if (g_pfor_sites[i].caller_rva == rva && g_pfor_sites[i].job_type == job_type) {
            auto& s = g_pfor_sites[i];
            ++s.calls;
            s.sum_count += static_cast<uint64_t>(std::max<int32_t>(0, count));
            s.min_count = std::min(s.min_count, count);
            s.max_count = std::max(s.max_count, count);
            return;
        }
    }
    if (n < kMaxPForSites) {
        g_pfor_sites[n] = PForSiteStat{ rva, job_type, 1, static_cast<uint64_t>(std::max<int32_t>(0, count)), count, count };
        g_pfor_site_count.store(n + 1, std::memory_order_relaxed);
    }
}

uint32_t __cdecl detour_get_core_count() {
    // InitTaskSystem spawns (GetCoreCount() - 1) workers by default, or clamps -threads to [4, GetCoreCount()].
    return std::clamp<uint32_t>(g_target_total_threads, 4u, 64u);
}

uint32_t __fastcall detour_worker_entry(void* worker_obj) {
    if (g_mimalloc_active) {
        mi_thread_init();
    }

    if (worker_obj && g_cfg.enable_topology_affinity && g_worker_offsets_valid && !g_topo.worker_cpus.empty()) {
        const int32_t worker_idx = *reinterpret_cast<const int32_t*>(reinterpret_cast<uintptr_t>(worker_obj) + g_off_worker_index);
        const int32_t priority = *reinterpret_cast<const int32_t*>(reinterpret_cast<uintptr_t>(worker_obj) + g_off_worker_priority);
        const uint32_t slot = static_cast<uint32_t>(worker_idx >= 0 ? worker_idx : 0) %
            static_cast<uint32_t>(g_topo.worker_cpus.size());
        const uint32_t cpu = g_topo.worker_cpus[slot];
        const bool pinned = threading::pin_thread_to_cpu(GetCurrentThread(), cpu);
        core::log_info("[Scheduler] tid={} Worker idx={} prio={} pinned to logical CPU {} (ok={})",
            GetCurrentThreadId(), worker_idx, priority, cpu, pinned);
    }

    const uint32_t ret = g_hook_worker_entry.unsafe_call<uint32_t>(worker_obj);
    if (g_mimalloc_active) {
        mi_thread_done();
    }
    return ret;
}

CPdxParallelForDescriptor* __fastcall detour_pfor_desc_ctor(
    CPdxParallelForDescriptor* self,
    int32_t begin,
    int32_t end,
    int32_t job_type,
    int32_t req_max_threads,
    void* task_ctx) {

    CPdxParallelForDescriptor* res = g_hook_pfor_desc_ctor.unsafe_call<CPdxParallelForDescriptor*>(
        self, begin, end, job_type, req_max_threads, task_ctx);

    if (g_pfor_xray_enabled && res) {
        const auto ret_addr = reinterpret_cast<uintptr_t>(_ReturnAddress());
        const uint32_t rva = (ret_addr > g_exe_base && ret_addr - g_exe_base < 0x10000000ULL)
            ? static_cast<uint32_t>(ret_addr - g_exe_base) : 0u;
        if(supply_window.depth==1)
            supply_window.mark(supply_clock(),rva,res->job_type,res->end-res->begin);
        // Supply stages already have exact counts. Sample other sites outside the hot path.
        static thread_local uint32_t sample=0;
        if(!supply_window.depth && (++sample%61)==0)
            record_pfor_site(rva, res->job_type, res->end - res->begin);
    }

    if (res && res->job_type != 3 && res->max_threads > 1) {
        const int32_t count = res->end - res->begin;

        if (g_p2_cfg.supply_split && res->job_type == 1) {
            const auto site = reinterpret_cast<uintptr_t>(_ReturnAddress()) - g_exe_base;
            const auto next = core::supply_chunk(site,count,res->max_threads,res->chunk_size);
            if (next != res->chunk_size) {
                res->chunk_size = next;
                g_stat_pfor_balanced_reshaped.fetch_add(1,std::memory_order_relaxed);
            }
            return res;
        }

        // Phase 2 Smart Batching #1: collapse 1..pfor_serial_threshold tiny loops to inline serial
        // to avoid task allocation, queue push, worker wake, and barrier latency overhead.
        if (g_p2_cfg.enable_smart_pfor_batching && count > 0 && count <= g_p2_cfg.pfor_serial_threshold) {
            res->job_type = 3;
            res->chunk_size = -1;
            g_stat_pfor_tiny_serial.fetch_add(1, std::memory_order_relaxed);
            return res;
        }

        // Phase 1 Dynamic Chunking: reshape job_type==0 static mega-chunks into balanced dynamic chunks
        if (g_cfg.enable_dynamic_chunking && res->job_type == 0 && count >= g_cfg.parallel_for_min_items) {
            const int32_t divisor = std::max<int32_t>(1, res->max_threads * g_cfg.parallel_for_chunks_per_thread);
            const int32_t dynamic_chunk = std::max<int32_t>(1, count / divisor);
            if (dynamic_chunk < res->chunk_size) {
                res->chunk_size = dynamic_chunk;
                g_stat_pfor_reshaped.fetch_add(1, std::memory_order_relaxed);
            }
            return res;
        }

        // Phase 2 Balanced Chunking: HOI4 job_type==1 only splits into (max_threads * 3) chunks.
        // On Supply hubs (440) and Province sweeps (10K-13K), heavy-tailed clusters stall 7 cores at the barrier.
        if (g_p2_cfg.enable_balanced_chunking && res->job_type == 1 && count >= 64) {
            const int32_t divisor = std::max<int32_t>(1, res->max_threads * g_p2_cfg.balanced_chunks_per_thread);
            const int32_t dynamic_chunk = std::max<int32_t>(1, count / divisor);
            if (dynamic_chunk < res->chunk_size) {
                res->chunk_size = dynamic_chunk;
                g_stat_pfor_balanced_reshaped.fetch_add(1, std::memory_order_relaxed);
            }
            return res;
        }

        // Phase 2 Smart Batching #2: amortize atomic cursor cache-line bouncing on large job_type==2 (chunkSize=1)
        // loops (e.g. CSupplySystem 13,414-province / multi-thousand-node sweeps) while keeping 16+ chunks/thread!
        if (g_p2_cfg.enable_smart_pfor_batching && res->job_type == 2 &&
            count >= g_p2_cfg.pfor_fine_batch_threshold) {
            const int32_t divisor = std::max<int32_t>(1, res->max_threads * 16);
            const int32_t batched_chunk = std::clamp<int32_t>(count / divisor, 2, g_p2_cfg.pfor_fine_max_chunk);
            if (batched_chunk > res->chunk_size) {
                res->chunk_size = batched_chunk;
                g_stat_pfor_fine_batched.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }

    return res;
}

void __fastcall detour_wake_workers(void* priority_bucket, int32_t count) {
    if (g_cfg.enable_wake_all_fix && count > 0) {
        // CTaskSystem::AddTask (0x25658a5) divides numTasks by 2 before calling WakeWorkers.
        // Restoring full count lets WakeWorkers wake every needed worker immediately (capped internally at worker_count).
        const int32_t boosted = (count <= 32) ? (count * 2) : count;
        g_hook_wake_workers.unsafe_call<void>(priority_bucket, boosted);
        return;
    }
    g_hook_wake_workers.unsafe_call<void>(priority_bucket, count);
}

void __fastcall detour_worker_sleep(void* wake_signal) {
    if (wake_signal && g_cfg.enable_hybrid_spin_wait && g_spin_ticks > 0) {
        auto& prof = profiling::TraceProfiler::instance();
        const int64_t last_tick = prof.last_sim_tick_qpc();
        const int64_t now = profiling::TraceProfiler::qpc_now();

        // Only spin while simulation is actively ticking (last tick within 50ms).
        // When paused or in main menu, sleep immediately with 0% CPU overhead!
        if (g_wake_state_offset_valid && last_tick != 0 && (now - last_tick) <= g_active_window_ticks) {
            const auto* state_ptr = reinterpret_cast<const volatile uint8_t*>(
                reinterpret_cast<uintptr_t>(wake_signal) + g_off_wake_signal_state);
            static thread_local core::SpinWindow window{};
            const bool adapt = g_cfg.adaptive_spin;
            const int64_t deadline = now + (adapt ? window.budget(g_spin_ticks) : g_spin_ticks);
            while (true) {
                for (int k = 0; k < 16; ++k) {
                    if (*state_ptr == 2) {
                        // Signaled before sleeping: original function will observe state==2,
                        // reset to 0, and return with ZERO kernel SleepConditionVariableSRW call,
                        // and the producer skipped WakeAllConditionVariable too!
                        if (adapt) window.observe(true);
                        add_spin_hit();
                        g_hook_worker_sleep.unsafe_call<void>(wake_signal);
                        return;
                    }
                    _mm_pause();
                    _mm_pause();
                    _mm_pause();
                    _mm_pause();
                }
                if (profiling::TraceProfiler::qpc_now() >= deadline) {
                    if (adapt) window.observe(false);
                    break;
                }
            }
        }
    }

    add_kernel_sleep();
    g_hook_worker_sleep.unsafe_call<void>(wake_signal);
}

} // namespace

void install_scheduler_hooks(
    const core::ThreadingConfig& cfg,
    const core::Phase2Config& p2_cfg,
    const threading::CpuTopology& topo,
    bool mimalloc_active,
    bool enable_pfor_xray) {
    g_cfg = cfg;
    core::log_info("[Lab4.2] adaptive_spin={} cap_us={} compact_lpt={}", cfg.enable_hybrid_spin_wait && cfg.adaptive_spin, cfg.spin_microseconds, p2_cfg.enable_ai_lpt_scheduling && p2_cfg.compact_lpt);
    g_p2_cfg = p2_cfg;
    g_topo = topo;
    g_mimalloc_active = mimalloc_active;
    g_pfor_xray_enabled = enable_pfor_xray;

    const uint32_t rec_workers = topo.recommended_worker_count(cfg);
    g_target_total_threads = rec_workers + 1;

    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);
    const double ticks_per_us = static_cast<double>(freq.QuadPart) / 1'000'000.0;
    g_spin_ticks = static_cast<int64_t>(cfg.spin_microseconds * ticks_per_us);
    g_active_window_ticks = static_cast<int64_t>(50'000.0 * ticks_per_us); // 50ms active window

    const auto exe_base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    g_exe_base = exe_base;

    auto try_hook = [&](const char* name, const char* sig, void* detour, SafetyHookInline& slot) {
        const auto m = core::scan_main_text_unique(sig);
        if (!m.is_unique()) {
            core::log_warn("[Scheduler] AOB mismatch for {} (matches={}); skipping cleanly.", name, m.match_count);
            return false;
        }
        auto h = safetyhook::InlineHook::create(reinterpret_cast<void*>(m.address), detour);
        if (!h) {
            core::log_error("[Scheduler] SafetyHook failed on {} @ RVA {:#x}; skipping.", name, m.address - exe_base);
            return false;
        }
        slot = std::move(*h);
        core::log_info("[Scheduler] Hooked {} @ RVA {:#x}", name, m.address - exe_base);
        core::CrashGuard::instance().register_active_hook(std::string("Scheduler:") + name);
        return true;
    };

    if (cfg.enable_topology_affinity || cfg.worker_threads > 0) {
        if (try_hook("GetCoreCount", sigs::kGetCoreCount, reinterpret_cast<void*>(&detour_get_core_count), g_hook_get_core_count)) {
            core::log_info("[Scheduler] Topology target: {} worker threads (+1 main = {} total)",
                rec_workers, g_target_total_threads);
        }
    }

    if (cfg.enable_topology_affinity || mimalloc_active) {
        const auto m_we = core::scan_main_text_unique(sigs::kTaskWorkerEntry);
        if (m_we.is_unique()) {
            const auto offs = core::OffsetResolver::extract_worker_entry_offsets(
                reinterpret_cast<const uint8_t*>(m_we.address), 0x80, m_we.address);
            if (offs) {
                g_off_worker_index = offs->worker_index;
                g_off_worker_priority = offs->worker_priority;
                g_worker_offsets_valid = true;
                core::log_info("[OffsetResolver] CTaskWorker offsets auto-resolved: index=+{:#x}, priority=+{:#x}",
                    g_off_worker_index, g_off_worker_priority);
            } else {
                core::log_warn("[OffsetResolver] Failed to resolve CTaskWorker offsets; worker affinity pinning safely disabled.");
            }
        }
        try_hook("CTaskWorker_Entry", sigs::kTaskWorkerEntry, reinterpret_cast<void*>(&detour_worker_entry), g_hook_worker_entry);
    }

    if (p2_cfg.supply_split || cfg.enable_dynamic_chunking || p2_cfg.enable_smart_pfor_batching || p2_cfg.enable_balanced_chunking) {
        try_hook("CPdxParallelForDescriptor_ctor", sigs::kParallelForDescCtor,
            reinterpret_cast<void*>(&detour_pfor_desc_ctor), g_hook_pfor_desc_ctor);
    }

    if (cfg.enable_wake_all_fix) {
        try_hook("CTaskSystem_WakeWorkers", sigs::kTaskSystemWakeWorkers,
            reinterpret_cast<void*>(&detour_wake_workers), g_hook_wake_workers);
    }

    if (cfg.enable_hybrid_spin_wait && cfg.spin_microseconds > 0) {
        const auto m_ws = core::scan_main_text_unique(sigs::kTaskWorkerSleep);
        if (m_ws.is_unique()) {
            const auto off_state = core::OffsetResolver::extract_wake_signal_state_offset(
                reinterpret_cast<const uint8_t*>(m_ws.address), 0x80, m_ws.address);
            if (off_state) {
                g_off_wake_signal_state = *off_state;
                g_wake_state_offset_valid = true;
                core::log_info("[OffsetResolver] WakeSignal::state offset auto-resolved: +{:#x}", g_off_wake_signal_state);
                try_hook("CTaskWorker_Sleep", sigs::kTaskWorkerSleep,
                    reinterpret_cast<void*>(&detour_worker_sleep), g_hook_worker_sleep);
            } else {
                core::log_warn("[OffsetResolver] Failed to resolve WakeSignal::state offset; skipping hybrid spin-wait cleanly.");
            }
        }
    }

    // Initialize unified Work-Stealing pool only if explicitly configured (ready for Phase 2/3)
    if (cfg.unified_pool_threads > 0) {
        g_unified_pool = std::make_unique<threading::WorkStealingPool>(
            static_cast<uint32_t>(cfg.unified_pool_threads),
            topo.worker_cpus,
            static_cast<uint32_t>(cfg.spin_microseconds),
            cfg.enable_topology_affinity);
        core::log_info("[Scheduler] Unified WorkStealingPool initialized with {} workers.", g_unified_pool->worker_count());
    }
}

void shutdown_scheduler_hooks() {
    core::log_info(
        "[Scheduler] Session stats: PFor static_reshaped={}, balanced_reshaped={}, fine_batched={}, tiny_serialized={}, HybridSpin fast-wake hits={}, Kernel sleeps={}",
        g_stat_pfor_reshaped.load(std::memory_order_relaxed),
        g_stat_pfor_balanced_reshaped.load(std::memory_order_relaxed),
        g_stat_pfor_fine_batched.load(std::memory_order_relaxed),
        g_stat_pfor_tiny_serial.load(std::memory_order_relaxed),
        g_stat_spin_hits.load(std::memory_order_relaxed),
        g_stat_kernel_sleeps.load(std::memory_order_relaxed));

    if (g_pfor_xray_enabled) {
        const size_t n = g_pfor_site_count.load(std::memory_order_relaxed);
        std::vector<PForSiteStat> sorted(g_pfor_sites.begin(), g_pfor_sites.begin() + n);
        std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
            return a.calls > b.calls;
        });
        core::log_info("=== PFOR NON-SUPPLY SAMPLE 1/61 ({} distinct sites) ===", n);
        for (size_t i = 0; i < std::min<size_t>(n, 35); ++i) {
            const auto& s = sorted[i];
            const double avg_n = s.calls > 0 ? static_cast<double>(s.sum_count) / static_cast<double>(s.calls) : 0.0;
            core::log_info("  RVA {:#010x} job_type={} calls={:6} count[min={:5} avg={:7.1f} max={:5}]",
                s.caller_rva, s.job_type, s.calls, s.min_count, avg_n, s.max_count);
        }
    }

    g_unified_pool.reset();
}

threading::WorkStealingPool* unified_pool() noexcept {
    return g_unified_pool.get();
}

} // namespace hoi4mt::hooks
