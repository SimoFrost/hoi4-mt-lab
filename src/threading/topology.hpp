#pragma once

#include "core/config.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace hoi4mt::threading {

struct CpuCoreInfo {
    uint32_t core_id = 0;
    uint16_t group = 0;
    uint8_t efficiency_class = 0;
    bool is_p_core = true;
    uint32_t l3_cluster_id = 0;
    uint64_t l3_size_bytes = 0;
    std::vector<uint32_t> logical_cpus; // global logical index within group 0
};

struct CpuTopology {
    uint32_t total_logical_cpus = 0;
    uint32_t total_physical_cores = 0;
    uint32_t p_core_count = 0;
    uint32_t e_core_count = 0;
    uint32_t l3_cluster_count = 0;
    uint32_t primary_l3_cluster_id = 0;
    bool has_hybrid_cores = false;
    bool has_multiple_l3_clusters = false;
    std::vector<CpuCoreInfo> cores;

    // Ordered affinity plan computed from ThreadingConfig:
    uint32_t main_thread_cpu = 0;
    std::vector<uint32_t> worker_cpus;

    static CpuTopology detect(const core::ThreadingConfig& cfg);

    [[nodiscard]] uint32_t recommended_worker_count(const core::ThreadingConfig& cfg) const noexcept;
    [[nodiscard]] std::string format_summary() const;
};

// Pins the given thread handle to a single logical CPU index (within processor group 0).
bool pin_thread_to_cpu(void* thread_handle, uint32_t logical_cpu) noexcept;

} // namespace hoi4mt::threading
