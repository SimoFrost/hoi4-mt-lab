#include "threading/work_stealing_pool.hpp"

#include <mimalloc.h>
#include <windows.h>
#include <immintrin.h>
#include <algorithm>
#include <stdexcept>

namespace hoi4mt::threading {

namespace {

thread_local int32_t tl_worker_id = -1;

inline int64_t qpc_now() noexcept {
    LARGE_INTEGER li{};
    QueryPerformanceCounter(&li);
    return li.QuadPart;
}

} // namespace

WorkStealingPool::WorkStealingPool(
    uint32_t num_workers,
    const std::vector<uint32_t>& worker_cpu_affinity,
    uint32_t spin_microseconds,
    bool pin_affinity,
    bool init_mimalloc_thread)
    : spin_microseconds_(spin_microseconds), init_mimalloc_thread_(init_mimalloc_thread) {

    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);
    qpc_freq_us_ = static_cast<double>(freq.QuadPart) / 1'000'000.0;

    num_workers = std::max<uint32_t>(1, num_workers);
    queues_.reserve(num_workers);
    for (uint32_t i = 0; i < num_workers; ++i) {
        queues_.push_back(std::make_unique<WorkerQueue>());
    }

    workers_.reserve(num_workers);
    for (uint32_t i = 0; i < num_workers; ++i) {
        const uint32_t cpu = !worker_cpu_affinity.empty()
            ? worker_cpu_affinity[i % worker_cpu_affinity.size()]
            : i;
        workers_.emplace_back(&WorkStealingPool::worker_loop, this, i, cpu, pin_affinity);
    }
}

WorkStealingPool::~WorkStealingPool() {
    stop_.store(true, std::memory_order_release);
    wake_all_workers();
    for (auto& t : workers_) {
        if (t.joinable()) {
            t.join();
        }
    }
}

void WorkStealingPool::wake_all_workers() noexcept {
    wake_epoch_.fetch_add(1, std::memory_order_release);
    WakeByAddressAll(&wake_epoch_);
}

void WorkStealingPool::submit(std::function<void()> task) {
    const uint32_t n = static_cast<uint32_t>(queues_.size());
    uint32_t idx = (tl_worker_id >= 0 && static_cast<uint32_t>(tl_worker_id) < n)
        ? static_cast<uint32_t>(tl_worker_id)
        : (submit_rr_.fetch_add(1, std::memory_order_relaxed) % n);

    {
        std::lock_guard lock(queues_[idx]->mutex);
        queues_[idx]->deque.push_back(std::move(task));
    }
    pending_tasks_.fetch_add(1, std::memory_order_release);
    wake_all_workers();
}

bool WorkStealingPool::try_pop_or_steal(uint32_t self_id, std::function<void()>& out_task) {
    const uint32_t n = static_cast<uint32_t>(queues_.size());

    // 1. LIFO pop from own deque (hot cache locality)
    if (self_id < n) {
        auto& q = *queues_[self_id];
        if (q.mutex.try_lock()) {
            bool got = false;
            if (!q.deque.empty()) {
                out_task = std::move(q.deque.back());
                q.deque.pop_back();
                got = true;
            }
            q.mutex.unlock();
            if (got) {
                pending_tasks_.fetch_sub(1, std::memory_order_acq_rel);
                return true;
            }
        }
    }

    // 2. FIFO steal from victim deques (largest/oldest work first)
    const uint32_t start = (self_id + 1) % n;
    for (uint32_t step = 0; step < n; ++step) {
        const uint32_t victim = (start + step) % n;
        auto& q = *queues_[victim];
        if (q.mutex.try_lock()) {
            bool got = false;
            if (!q.deque.empty()) {
                out_task = std::move(q.deque.front());
                q.deque.pop_front();
                got = true;
            }
            q.mutex.unlock();
            if (got) {
                pending_tasks_.fetch_sub(1, std::memory_order_acq_rel);
                return true;
            }
        }
    }
    return false;
}

void WorkStealingPool::worker_loop(uint32_t worker_id, uint32_t cpu_index, bool pin_affinity) {
    tl_worker_id = static_cast<int32_t>(worker_id);
    if (init_mimalloc_thread_) {
        mi_thread_init();
    }
    if (pin_affinity) {
        pin_thread_to_cpu(GetCurrentThread(), cpu_index);
    }

    const int64_t spin_ticks = static_cast<int64_t>(spin_microseconds_ * qpc_freq_us_);

    while (!stop_.load(std::memory_order_acquire)) {
        std::function<void()> task;
        if (try_pop_or_steal(worker_id, task)) {
            task();
            continue;
        }

        // Hybrid user-mode spin before WaitOnAddress kernel sleep
        if (spin_ticks > 0) {
            const int64_t deadline = qpc_now() + spin_ticks;
            bool found = false;
            while (qpc_now() < deadline && !stop_.load(std::memory_order_relaxed)) {
                if (pending_tasks_.load(std::memory_order_acquire) > 0 && try_pop_or_steal(worker_id, task)) {
                    found = true;
                    break;
                }
                _mm_pause();
                _mm_pause();
            }
            if (found) {
                task();
                continue;
            }
        }

        if (stop_.load(std::memory_order_acquire)) break;

        uint32_t observed = wake_epoch_.load(std::memory_order_acquire);
        if (pending_tasks_.load(std::memory_order_acquire) == 0 && !stop_.load(std::memory_order_acquire)) {
            WaitOnAddress(&wake_epoch_, &observed, sizeof(observed), INFINITE);
        }
    }
    if (init_mimalloc_thread_) {
        mi_thread_done();
    }
}

void WorkStealingPool::parallel_for(
    int32_t begin,
    int32_t end,
    int32_t chunks_per_thread,
    const std::function<void(int32_t, int32_t)>& fn) {

    const int32_t count = end - begin;
    if (count <= 0) return;

    const uint32_t total_threads = worker_count() + 1;
    if (count == 1 || total_threads <= 1) {
        fn(begin, end);
        return;
    }

    const int32_t factor = std::max(1, chunks_per_thread);
    const int32_t chunk_size = std::max<int32_t>(1, count / static_cast<int32_t>(total_threads * factor));
    const int32_t num_chunks = (count + chunk_size - 1) / chunk_size;

    if (num_chunks <= 1) {
        fn(begin, end);
        return;
    }

    std::atomic<int32_t> next_idx{ begin };
    const uint32_t helpers = std::min<uint32_t>(worker_count(), static_cast<uint32_t>(num_chunks - 1));
    std::atomic<uint32_t> remaining{ helpers };

    auto drain_chunks = [&]() {
        while (true) {
            const int32_t start = next_idx.fetch_add(chunk_size, std::memory_order_relaxed);
            if (start >= end) break;
            const int32_t stop_at = std::min(start + chunk_size, end);
            fn(start, stop_at);
        }
    };

    for (uint32_t i = 0; i < helpers; ++i) {
        submit([&]() {
            drain_chunks();
            if (remaining.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                WakeByAddressAll(&remaining);
            }
        });
    }

    // Calling thread helps drain chunks too
    drain_chunks();

    // Wait for helper workers using brief spin then WaitOnAddress
    uint32_t rem = remaining.load(std::memory_order_acquire);
    int spin = 0;
    while (rem > 0) {
        if (spin < 256) {
            _mm_pause();
            ++spin;
        } else {
            WaitOnAddress(&remaining, &rem, sizeof(rem), INFINITE);
        }
        rem = remaining.load(std::memory_order_acquire);
    }
}

void WorkStealingPool::execute_dag(const std::vector<DagNode>& nodes) {
    const size_t n = nodes.size();
    if (n == 0) return;

    std::vector<std::vector<size_t>> dependents(n);
    auto indegree = std::make_unique<std::atomic<uint32_t>[]>(n);

    for (size_t i = 0; i < n; ++i) {
        indegree[i].store(static_cast<uint32_t>(nodes[i].dependencies.size()), std::memory_order_relaxed);
        for (size_t dep : nodes[i].dependencies) {
            if (dep >= n || dep == i) {
                throw std::invalid_argument("Invalid DAG dependency index");
            }
            dependents[dep].push_back(i);
        }
    }

    std::atomic<uint32_t> remaining{ static_cast<uint32_t>(n) };

    std::function<void(size_t)> schedule_node;
    schedule_node = [&](size_t idx) {
        submit([&, idx]() {
            if (nodes[idx].work) {
                nodes[idx].work();
            }
            for (size_t next : dependents[idx]) {
                if (indegree[next].fetch_sub(1, std::memory_order_acq_rel) == 1) {
                    schedule_node(next);
                }
            }
            if (remaining.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                WakeByAddressAll(&remaining);
            }
        });
    };

    size_t roots_launched = 0;
    for (size_t i = 0; i < n; ++i) {
        if (nodes[i].dependencies.empty()) {
            schedule_node(i);
            ++roots_launched;
        }
    }

    if (roots_launched == 0) {
        throw std::invalid_argument("Cycle detected in DAG: no root nodes");
    }

    // Calling thread helps steal & run DAG tasks while waiting
    uint32_t rem = remaining.load(std::memory_order_acquire);
    while (rem > 0) {
        std::function<void()> stolen;
        if (try_pop_or_steal(worker_count(), stolen)) {
            stolen();
        } else {
            WaitOnAddress(&remaining, &rem, sizeof(rem), 1);
        }
        rem = remaining.load(std::memory_order_acquire);
    }
}

} // namespace hoi4mt::threading
