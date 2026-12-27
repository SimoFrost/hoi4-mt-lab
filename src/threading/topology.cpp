#include "threading/topology.hpp"

#include <windows.h>
#include <algorithm>
#include <format>
#include <unordered_map>

namespace hoi4mt::threading {

namespace {

struct L3Cluster {
    uint32_t id = 0;
    uint16_t group = 0;
    KAFFINITY mask = 0;
    uint64_t size_bytes = 0;
    uint32_t p_core_count = 0;
};

} // namespace

CpuTopology CpuTopology::detect(const core::ThreadingConfig& cfg) {
    CpuTopology topo{};

    // 1. Query physical cores
    DWORD core_buf_len = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &core_buf_len);
    std::vector<uint8_t> core_buf(core_buf_len);
    if (core_buf_len > 0 &&
        GetLogicalProcessorInformationEx(
            RelationProcessorCore,
            reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(core_buf.data()),
            &core_buf_len)) {

        uint8_t max_eff = 0;
        uint8_t min_eff = 255;
        uint32_t core_idx = 0;

        size_t offset = 0;
        while (offset < core_buf_len) {
            const auto* info = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(core_buf.data() + offset);
            if (info->Relationship == RelationProcessorCore && info->Processor.GroupCount > 0) {
                const auto& gm = info->Processor.GroupMask[0];
                if (gm.Group == 0) {
                    CpuCoreInfo ci{};
                    ci.core_id = core_idx++;
                    ci.group = gm.Group;
                    ci.efficiency_class = info->Processor.EfficiencyClass;
                    max_eff = std::max(max_eff, ci.efficiency_class);
                    min_eff = std::min(min_eff, ci.efficiency_class);

                    for (uint32_t bit = 0; bit < 64; ++bit) {
                        if (gm.Mask & (KAFFINITY(1) << bit)) {
                            ci.logical_cpus.push_back(bit);
                            ++topo.total_logical_cpus;
                        }
                    }
                    if (!ci.logical_cpus.empty()) {
                        topo.cores.push_back(std::move(ci));
                    }
                }
            }
            if (info->Size == 0) break;
            offset += info->Size;
        }

        topo.total_physical_cores = static_cast<uint32_t>(topo.cores.size());
        topo.has_hybrid_cores = (max_eff > min_eff);
        for (auto& c : topo.cores) {
            c.is_p_core = !topo.has_hybrid_cores || (c.efficiency_class == max_eff);
            if (c.is_p_core) ++topo.p_core_count;
            else ++topo.e_core_count;
        }
    }

    // Fallback if API returned nothing
    if (topo.cores.empty()) {
        SYSTEM_INFO si{};
        GetSystemInfo(&si);
        const uint32_t n = std::max<uint32_t>(1, si.dwNumberOfProcessors);
        topo.total_logical_cpus = n;
        topo.total_physical_cores = n;
        topo.p_core_count = n;
        for (uint32_t i = 0; i < n; ++i) {
            CpuCoreInfo ci{};
            ci.core_id = i;
            ci.is_p_core = true;
            ci.logical_cpus.push_back(i);
            topo.cores.push_back(std::move(ci));
        }
    }

    // 2. Query L3 cache clusters (identifies AMD CCDs / Intel LLC groups)
    std::vector<L3Cluster> clusters;
    DWORD cache_buf_len = 0;
    GetLogicalProcessorInformationEx(RelationCache, nullptr, &cache_buf_len);
    std::vector<uint8_t> cache_buf(cache_buf_len);
    if (cache_buf_len > 0 &&
        GetLogicalProcessorInformationEx(
            RelationCache,
            reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(cache_buf.data()),
            &cache_buf_len)) {
        size_t offset = 0;
        while (offset < cache_buf_len) {
            const auto* info = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(cache_buf.data() + offset);
            if (info->Relationship == RelationCache && info->Cache.Level == 3 && info->Cache.GroupMask.Group == 0) {
                L3Cluster cl{};
                cl.id = static_cast<uint32_t>(clusters.size());
                cl.group = info->Cache.GroupMask.Group;
                cl.mask = info->Cache.GroupMask.Mask;
                cl.size_bytes = info->Cache.CacheSize;
                clusters.push_back(cl);
            }
            if (info->Size == 0) break;
            offset += info->Size;
        }
    }

    if (!clusters.empty()) {
        for (auto& c : topo.cores) {
            const KAFFINITY first_bit = KAFFINITY(1) << c.logical_cpus[0];
            for (auto& cl : clusters) {
                if (cl.mask & first_bit) {
                    c.l3_cluster_id = cl.id;
                    c.l3_size_bytes = cl.size_bytes;
                    if (c.is_p_core) ++cl.p_core_count;
                    break;
                }
            }
        }
        topo.l3_cluster_count = static_cast<uint32_t>(clusters.size());
        topo.has_multiple_l3_clusters = (clusters.size() > 1);

        // Pick primary cluster: prefer largest P-core count, then largest L3 cache size (favors X3D V-Cache CCD!)
        auto best = std::max_element(clusters.begin(), clusters.end(), [](const L3Cluster& a, const L3Cluster& b) {
            if (a.p_core_count != b.p_core_count) return a.p_core_count < b.p_core_count;
            return a.size_bytes < b.size_bytes;
        });
        topo.primary_l3_cluster_id = best->id;
    } else {
        topo.l3_cluster_count = 1;
        topo.primary_l3_cluster_id = 0;
    }

    // 3. Build deterministic, topology-optimal affinity plan:
    //    - Main thread gets logical CPU 0 of first P-core in primary L3 cluster.
    //    - Workers get remaining physical P-cores in primary L3 cluster first,
    //      then primary L3 SMT siblings (if allow_smt), then secondary L3 P-cores (if !prefer_single_ccd),
    //      then E-cores only if !prefer_p_cores or core count is otherwise < 4.
    std::vector<const CpuCoreInfo*> primary_p;
    std::vector<const CpuCoreInfo*> other_p;
    std::vector<const CpuCoreInfo*> e_cores;

    for (const auto& c : topo.cores) {
        if (c.is_p_core) {
            if (c.l3_cluster_id == topo.primary_l3_cluster_id) primary_p.push_back(&c);
            else other_p.push_back(&c);
        } else {
            e_cores.push_back(&c);
        }
    }

    const CpuCoreInfo* main_core = !primary_p.empty() ? primary_p.front() : &topo.cores.front();
    topo.main_thread_cpu = main_core->logical_cpus.front();

    auto append_primary_threads = [&](const std::vector<const CpuCoreInfo*>& list, bool skip_main_core) {
        for (const auto* c : list) {
            if (skip_main_core && c == main_core) continue;
            topo.worker_cpus.push_back(c->logical_cpus.front());
        }
    };
    auto append_smt_threads = [&](const std::vector<const CpuCoreInfo*>& list, bool include_main_core_smt) {
        for (const auto* c : list) {
            if (!include_main_core_smt && c == main_core) continue;
            for (size_t k = 1; k < c->logical_cpus.size(); ++k) {
                topo.worker_cpus.push_back(c->logical_cpus[k]);
            }
        }
    };

    // Tier 1: Remaining physical P-cores in primary L3 cluster (best cache locality, zero SMT contention)
    append_primary_threads(primary_p, true);

    // Tier 2: Either secondary L3 P-cores (if !prefer_single_ccd) or primary L3 SMT siblings (if allow_smt)
    if (!cfg.prefer_single_ccd) {
        append_primary_threads(other_p, false);
    }
    if (cfg.allow_smt) {
        // Put non-main-core SMT siblings first, then main-core's SMT sibling last so main thread stays uncontended
        append_smt_threads(primary_p, false);
        if (!cfg.prefer_single_ccd) {
            append_smt_threads(other_p, false);
        }
        append_smt_threads(primary_p, true); // deduped below
    }
    if (cfg.prefer_single_ccd && topo.worker_cpus.size() < 4) {
        append_primary_threads(other_p, false);
    }
    if (!cfg.prefer_p_cores || topo.worker_cpus.size() < 4) {
        append_primary_threads(e_cores, false);
    }

    // Deduplicate while preserving priority order
    std::vector<uint32_t> unique_workers;
    unique_workers.reserve(topo.worker_cpus.size());
    for (uint32_t cpu : topo.worker_cpus) {
        if (cpu == topo.main_thread_cpu) continue;
        if (std::find(unique_workers.begin(), unique_workers.end(), cpu) == unique_workers.end()) {
            unique_workers.push_back(cpu);
        }
    }
    if (unique_workers.empty()) {
        unique_workers.push_back(topo.main_thread_cpu);
    }
    topo.worker_cpus = std::move(unique_workers);

    return topo;
}

uint32_t CpuTopology::recommended_worker_count(const core::ThreadingConfig& cfg) const noexcept {
    if (cfg.worker_threads > 0) {
        return static_cast<uint32_t>(std::clamp(cfg.worker_threads, 1, 63));
    }

    // Automatic topology-aware selection:
    // - Never exceed available prioritized worker_cpus.
    // - Cap automatic default to 16 workers to avoid barrier sync saturation on 24-64T CPUs.
    uint32_t count = static_cast<uint32_t>(worker_cpus.size());
    count = std::clamp(count, 3u, 16u);
    return count;
}

std::string CpuTopology::format_summary() const {
    return std::format(
        "{}P/{}E physical cores ({} logical), {} L3 cluster(s) [primary=#{}], hybrid={}, main_cpu={}, prioritized_workers={}",
        p_core_count, e_core_count, total_logical_cpus,
        l3_cluster_count, primary_l3_cluster_id,
        has_hybrid_cores ? "yes" : "no",
        main_thread_cpu, worker_cpus.size());
}

bool pin_thread_to_cpu(void* thread_handle, uint32_t logical_cpu) noexcept {
    if (logical_cpu >= 64) return false;
    HANDLE h = thread_handle ? static_cast<HANDLE>(thread_handle) : GetCurrentThread();
    const DWORD_PTR mask = DWORD_PTR(1) << logical_cpu;
    return SetThreadAffinityMask(h, mask) != 0;
}

} // namespace hoi4mt::threading
