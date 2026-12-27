#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

namespace hoi4mt::profiling {

struct TraceEvent {
    const char* name = nullptr;
    int64_t start_qpc = 0;
    int64_t end_qpc = 0;
    uint32_t tid = 0;
};

struct LatencySummary {
    size_t count = 0;
    double mean_ms = 0.0;
    double p50_ms = 0.0;
    double p95_ms = 0.0;
    double p99_ms = 0.0;
    double max_ms = 0.0;
    double total_ms = 0.0;
};

class TraceProfiler {
public:
    static TraceProfiler& instance() noexcept;

    void init(
        bool enable_tick_metrics,
        bool enable_scope_trace,
        uint32_t max_events_per_thread,
        int summary_log_interval_days,
        const std::filesystem::path& output_dir);

    void shutdown();

    [[nodiscard]] bool tick_metrics_enabled() const noexcept {
        return tick_metrics_enabled_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] bool scope_trace_enabled() const noexcept {
        return scope_trace_enabled_.load(std::memory_order_relaxed);
    }

    // Ultra-fast lock-free per-thread event recording (zero heap allocation after thread init).
    void record_scope(const char* name, int64_t start_qpc, int64_t end_qpc) noexcept;

    // Records top-level HourlyUpdate / DailyUpdate ticks and updates active-tick QPC timestamp.
    void record_hourly_tick(int64_t start_qpc, int64_t end_qpc);
    void record_daily_tick(int64_t start_qpc, int64_t end_qpc);

    // Returns last observed simulation tick QPC timestamp (used by hybrid spin-wait to sleep 0% CPU when paused).
    [[nodiscard]] int64_t last_sim_tick_qpc() const noexcept {
        return last_sim_tick_qpc_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] int64_t qpc_frequency() const noexcept { return qpc_freq_; }

    // Monotonic tick sequence counters & EMA hourly duration for Phase 3 Speed-5 Frame-Budget Pacing.
    [[nodiscard]] uint64_t hourly_seq() const noexcept {
        return hourly_seq_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] uint64_t daily_seq() const noexcept {
        return daily_seq_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] int64_t ema_hourly_qpc() const noexcept {
        return ema_hourly_qpc_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] double ema_hourly_ms() const noexcept {
        return static_cast<double>(ema_hourly_qpc_.load(std::memory_order_relaxed)) * 1000.0 /
               static_cast<double>(qpc_freq_);
    }

    // Active real-world wall-clock time per game day (includes rendering, UI, alerts, DX11 Present, and DailyUpdate;
    // automatically excludes save-load wait and user pauses >= 2.0s).
    [[nodiscard]] double compute_wall_ms_per_day() const;

    [[nodiscard]] LatencySummary compute_hourly_summary() const;
    [[nodiscard]] LatencySummary compute_daily_summary() const;

    // Writes Perfetto / Chrome Tracing JSON file ("traceEvents").
    bool export_chrome_trace(const std::filesystem::path& json_path);

    // Logs current benchmark metrics summary.
    void log_summary(const char* tag) const;

    static int64_t qpc_now() noexcept;

private:
    struct ThreadBuffer {
        uint32_t tid = 0;
        std::vector<TraceEvent> ring;
        std::atomic<uint64_t> write_count{ 0 };
    };

    TraceProfiler() = default;
    ThreadBuffer* get_or_create_thread_buffer();
    static LatencySummary summarize_samples(const std::vector<double>& samples);

    int64_t qpc_freq_ = 1;
    int64_t origin_qpc_ = 0;
    std::atomic<bool> tick_metrics_enabled_{ false };
    std::atomic<bool> scope_trace_enabled_{ false };
    std::atomic<int64_t> last_sim_tick_qpc_{ 0 };
    std::atomic<uint64_t> hourly_seq_{ 0 };
    std::atomic<uint64_t> daily_seq_{ 0 };
    std::atomic<int64_t> ema_hourly_qpc_{ 0 };

    uint32_t max_events_per_thread_ = 65536;
    int summary_log_interval_days_ = 30;
    std::filesystem::path output_dir_;

    mutable std::mutex metrics_mutex_;
    std::vector<double> hourly_ms_;
    std::vector<double> daily_ms_;
    int64_t prev_hourly_end_qpc_ = 0;
    int64_t active_wall_qpc_ = 0;
    uint64_t active_wall_hours_ = 0;

    std::mutex buffers_mutex_;
    std::vector<std::unique_ptr<ThreadBuffer>> thread_buffers_;
};

} // namespace hoi4mt::profiling
