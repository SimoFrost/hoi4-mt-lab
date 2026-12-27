#pragma once

#include "threading/topology.hpp"

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace hoi4mt::threading {

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)
#endif

// Unified topology-aware Work-Stealing thread pool with adaptive hybrid spin-wait.
// Powers Phase 2 parallel Read-Phase loops and Phase 3 Vic3-style TickTask DAG execution.
class WorkStealingPool {
public:
    explicit WorkStealingPool(
        uint32_t num_workers,
        const std::vector<uint32_t>& worker_cpu_affinity = {},
        uint32_t spin_microseconds = 80,
        bool pin_affinity = true,
        bool init_mimalloc_thread = false);
    ~WorkStealingPool();

    WorkStealingPool(const WorkStealingPool&) = delete;
    WorkStealingPool& operator=(const WorkStealingPool&) = delete;

    // Submits a single task to the pool.
    void submit(std::function<void()> task);

    // Executes fn(chunk_begin, chunk_end) across [begin, end) with dynamic work-stealing chunks.
    // Calling thread participates in execution to avoid idle main-thread overhead.
    void parallel_for(
        int32_t begin,
        int32_t end,
        int32_t chunks_per_thread,
        const std::function<void(int32_t, int32_t)>& fn);

    // Minimal Vic3-inspired DAG task node & deterministic dependency execution (Phase 3 foundation).
    struct DagNode {
        const char* name = "";
        std::function<void()> work;
        std::vector<size_t> dependencies; // indices into DagNode vector that must complete first
    };
    void execute_dag(const std::vector<DagNode>& nodes);

    [[nodiscard]] uint32_t worker_count() const noexcept { return static_cast<uint32_t>(workers_.size()); }

private:
    struct alignas(64) WorkerQueue {
        std::mutex mutex;
        std::deque<std::function<void()>> deque;
    };

    void worker_loop(uint32_t worker_id, uint32_t cpu_index, bool pin_affinity);
    bool try_pop_or_steal(uint32_t self_id, std::function<void()>& out_task);
    void wake_all_workers() noexcept;

    std::vector<std::unique_ptr<WorkerQueue>> queues_;
    std::vector<std::thread> workers_;

    alignas(64) std::atomic<bool> stop_{ false };
    alignas(64) std::atomic<uint32_t> wake_epoch_{ 0 };
    alignas(64) std::atomic<uint32_t> pending_tasks_{ 0 };
    alignas(64) std::atomic<uint32_t> submit_rr_{ 0 };

    uint32_t spin_microseconds_ = 80;
    double qpc_freq_us_ = 1.0;
    bool init_mimalloc_thread_ = false;
};

#ifdef _MSC_VER
#pragma warning(pop)
#endif

} // namespace hoi4mt::threading
