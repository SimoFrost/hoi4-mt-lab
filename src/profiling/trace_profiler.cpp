#include "profiling/trace_profiler.hpp"
#include "core/logger.hpp"

#include <windows.h>
#include <algorithm>
#include <chrono>
#include <ctime>
#include <format>
#include <fstream>
#include <numeric>

namespace hoi4mt::profiling {

namespace {

thread_local void* tl_cached_buf = nullptr;

std::string json_escape(const char* s) {
    if (!s) return "unknown";
    std::string out;
    out.reserve(48);
    for (const char* p = s; *p && out.size() < 128; ++p) {
        const unsigned char c = static_cast<unsigned char>(*p);
        if (c == '"' || c == '\\') {
            out.push_back('\\');
            out.push_back(static_cast<char>(c));
        } else if (c >= 32 && c < 127) {
            out.push_back(static_cast<char>(c));
        }
    }
    return out.empty() ? "unknown" : out;
}

} // namespace

TraceProfiler& TraceProfiler::instance() noexcept {
    static TraceProfiler inst;
    return inst;
}

int64_t TraceProfiler::qpc_now() noexcept {
    LARGE_INTEGER li{};
    QueryPerformanceCounter(&li);
    return li.QuadPart;
}

void TraceProfiler::init(
    bool enable_tick_metrics,
    bool enable_scope_trace,
    uint32_t max_events_per_thread,
    int summary_log_interval_days,
    const std::filesystem::path& output_dir) {

    LARGE_INTEGER f{};
    QueryPerformanceFrequency(&f);
    qpc_freq_ = std::max<int64_t>(1, f.QuadPart);
    origin_qpc_ = qpc_now();

    max_events_per_thread_ = std::max<uint32_t>(1024, max_events_per_thread);
    summary_log_interval_days_ = std::max(1, summary_log_interval_days);
    output_dir_ = output_dir;

    {
        std::lock_guard lock(metrics_mutex_);
        hourly_ms_.clear();
        daily_ms_.clear();
        hourly_ms_.reserve(16384);
        daily_ms_.reserve(1024);
        prev_hourly_end_qpc_ = 0;
        active_wall_qpc_ = 0;
        active_wall_hours_ = 0;
    }

    hourly_seq_.store(0, std::memory_order_relaxed);
    daily_seq_.store(0, std::memory_order_relaxed);
    ema_hourly_qpc_.store(0, std::memory_order_relaxed);
    tick_metrics_enabled_.store(enable_tick_metrics, std::memory_order_release);
    scope_trace_enabled_.store(enable_scope_trace, std::memory_order_release);
}

void TraceProfiler::shutdown() {
    const bool had_metrics = tick_metrics_enabled_.exchange(false, std::memory_order_acq_rel);
    const bool had_trace = scope_trace_enabled_.exchange(false, std::memory_order_acq_rel);

    if (had_metrics) {
        log_summary("FINAL");
    }

    if (had_trace && !output_dir_.empty()) {
        const auto now = std::chrono::system_clock::now();
        const std::time_t tt = std::chrono::system_clock::to_time_t(now);
        std::tm tm_local{};
        localtime_s(&tm_local, &tt);
        const auto fname = std::format("hoi4mt_trace_{:04d}{:02d}{:02d}_{:02d}{:02d}{:02d}.json",
            tm_local.tm_year + 1900, tm_local.tm_mon + 1, tm_local.tm_mday,
            tm_local.tm_hour, tm_local.tm_min, tm_local.tm_sec);
        const auto path = output_dir_ / fname;
        if (export_chrome_trace(path)) {
            core::log_info("Exported Perfetto/Chrome Trace to {}", path.string());
        }
    }
}

TraceProfiler::ThreadBuffer* TraceProfiler::get_or_create_thread_buffer() {
    if (tl_cached_buf) {
        return static_cast<ThreadBuffer*>(tl_cached_buf);
    }
    auto buf = std::make_unique<ThreadBuffer>();
    buf->tid = GetCurrentThreadId();
    buf->ring.resize(max_events_per_thread_);
    ThreadBuffer* raw = buf.get();
    {
        std::lock_guard lock(buffers_mutex_);
        thread_buffers_.push_back(std::move(buf));
    }
    tl_cached_buf = raw;
    return raw;
}

void TraceProfiler::record_scope(const char* name, int64_t start_qpc, int64_t end_qpc) noexcept {
    if (!scope_trace_enabled_.load(std::memory_order_relaxed)) return;
    if (end_qpc <= start_qpc) return;

    try {
        ThreadBuffer* buf = get_or_create_thread_buffer();
        const uint64_t idx = buf->write_count.fetch_add(1, std::memory_order_relaxed);
        auto& slot = buf->ring[idx % buf->ring.size()];
        slot.name = name;
        slot.start_qpc = start_qpc;
        slot.end_qpc = end_qpc;
        slot.tid = buf->tid;
    } catch (...) {
    }
}

void TraceProfiler::record_hourly_tick(int64_t start_qpc, int64_t end_qpc) {
    last_sim_tick_qpc_.store(end_qpc, std::memory_order_relaxed);
    const uint64_t seq = hourly_seq_.fetch_add(1, std::memory_order_relaxed);
    if (seq == 0 && origin_qpc_ > 0 && tick_metrics_enabled_.load(std::memory_order_relaxed)) {
        const double startup_s = static_cast<double>(start_qpc - origin_qpc_) / static_cast<double>(qpc_freq_);
        core::log_info("[STARTUP] First HourlyTick reached at +{:.3f}s", startup_s);
    }

    const int64_t dur_qpc = end_qpc - start_qpc;
    if (dur_qpc > 0) {
        const int64_t prev_ema = ema_hourly_qpc_.load(std::memory_order_relaxed);
        const int64_t next_ema = (prev_ema == 0) ? dur_qpc : ((prev_ema * 7 + dur_qpc) >> 3);
        ema_hourly_qpc_.store(next_ema, std::memory_order_relaxed);
    }

    if (scope_trace_enabled_.load(std::memory_order_relaxed)) {
        record_scope("CGameState::HourlyUpdate", start_qpc, end_qpc);
    }
    if (!tick_metrics_enabled_.load(std::memory_order_relaxed)) return;

    const double ms = static_cast<double>(dur_qpc) * 1000.0 / static_cast<double>(qpc_freq_);
    std::lock_guard lock(metrics_mutex_);
    hourly_ms_.push_back(ms);
    if (prev_hourly_end_qpc_ != 0) {
        const int64_t wall_dt = end_qpc - prev_hourly_end_qpc_;
        // Count wall-clock interval only when actively ticking (< 2.0s gap excludes user pauses)
        if (wall_dt > 0 && wall_dt < (qpc_freq_ * 2)) {
            active_wall_qpc_ += wall_dt;
            ++active_wall_hours_;
        }
    }
    prev_hourly_end_qpc_ = end_qpc;
}

void TraceProfiler::record_daily_tick(int64_t start_qpc, int64_t end_qpc) {
    last_sim_tick_qpc_.store(end_qpc, std::memory_order_relaxed);
    daily_seq_.fetch_add(1, std::memory_order_relaxed);
    if (scope_trace_enabled_.load(std::memory_order_relaxed)) {
        record_scope("CGameState::DailyUpdate", start_qpc, end_qpc);
    }
    if (!tick_metrics_enabled_.load(std::memory_order_relaxed)) return;

    const double ms = static_cast<double>(end_qpc - start_qpc) * 1000.0 / static_cast<double>(qpc_freq_);
    size_t day_count = 0;
    {
        std::lock_guard lock(metrics_mutex_);
        daily_ms_.push_back(ms);
        day_count = daily_ms_.size();
    }
    if (day_count > 0 && (day_count % static_cast<size_t>(summary_log_interval_days_) == 0)) {
        log_summary("INTERVAL");
    }
}

LatencySummary TraceProfiler::summarize_samples(const std::vector<double>& samples) {
    LatencySummary s{};
    if (samples.empty()) return s;

    std::vector<double> sorted = samples;
    std::sort(sorted.begin(), sorted.end());

    s.count = sorted.size();
    s.total_ms = std::accumulate(sorted.begin(), sorted.end(), 0.0);
    s.mean_ms = s.total_ms / static_cast<double>(s.count);
    s.max_ms = sorted.back();

    auto pct = [&](double p) {
        const size_t idx = std::min(s.count - 1, static_cast<size_t>(p * static_cast<double>(s.count - 1)));
        return sorted[idx];
    };
    s.p50_ms = pct(0.50);
    s.p95_ms = pct(0.95);
    s.p99_ms = pct(0.99);
    return s;
}

LatencySummary TraceProfiler::compute_hourly_summary() const {
    std::lock_guard lock(metrics_mutex_);
    return summarize_samples(hourly_ms_);
}

LatencySummary TraceProfiler::compute_daily_summary() const {
    std::lock_guard lock(metrics_mutex_);
    return summarize_samples(daily_ms_);
}

double TraceProfiler::compute_wall_ms_per_day() const {
    std::lock_guard lock(metrics_mutex_);
    if (active_wall_hours_ == 0 || active_wall_qpc_ <= 0) {
        return 0.0;
    }
    const double total_wall_ms = static_cast<double>(active_wall_qpc_) * 1000.0 / static_cast<double>(qpc_freq_);
    return (total_wall_ms / static_cast<double>(active_wall_hours_)) * 24.0;
}

void TraceProfiler::log_summary(const char* tag) const {
    const auto h = compute_hourly_summary();
    const auto d = compute_daily_summary();
    if (h.count == 0 && d.count == 0) return;

    const double est_day_ms = (h.mean_ms * 24.0) + d.mean_ms;
    const double days_per_sec = est_day_ms > 0.001 ? (1000.0 / est_day_ms) : 0.0;
    const double wall_day_ms = compute_wall_ms_per_day();
    const double real_days_per_sec = wall_day_ms > 0.001 ? (1000.0 / wall_day_ms) : 0.0;
    const double spike_ratio = h.mean_ms > 0.001 ? (d.mean_ms / h.mean_ms) : 0.0;

    core::log_info(
        "[METRICS:{}] Hourly(n={}): mean={:.3f}ms p50={:.3f}ms p95={:.3f}ms p99={:.3f}ms max={:.3f}ms | "
        "Daily(n={}): mean={:.3f}ms p50={:.3f}ms p95={:.3f}ms p99={:.3f}ms max={:.3f}ms | "
        "EstSim={:.2f}ms/day ({:.2f} days/s), Wall={:.2f}ms/day ({:.2f} real days/s), DailySpike={:.1f}x",
        tag,
        h.count, h.mean_ms, h.p50_ms, h.p95_ms, h.p99_ms, h.max_ms,
        d.count, d.mean_ms, d.p50_ms, d.p95_ms, d.p99_ms, d.max_ms,
        est_day_ms, days_per_sec, wall_day_ms, real_days_per_sec, spike_ratio);
}

bool TraceProfiler::export_chrome_trace(const std::filesystem::path& json_path) {
    std::error_code ec;
    if (json_path.has_parent_path()) {
        std::filesystem::create_directories(json_path.parent_path(), ec);
    }

    std::ofstream out(json_path, std::ios::out | std::ios::trunc);
    if (!out.is_open()) return false;

    const double to_us = 1'000'000.0 / static_cast<double>(qpc_freq_);
    out << "{\"traceEvents\":[\n";
    bool first = true;

    std::lock_guard lock(buffers_mutex_);
    for (const auto& buf : thread_buffers_) {
        const uint64_t total = buf->write_count.load(std::memory_order_acquire);
        const size_t cap = buf->ring.size();
        const size_t count = static_cast<size_t>(std::min<uint64_t>(total, cap));
        const uint64_t start_idx = total > cap ? (total - cap) : 0;

        for (size_t i = 0; i < count; ++i) {
            const auto& ev = buf->ring[(start_idx + i) % cap];
            if (!ev.name || ev.end_qpc <= ev.start_qpc) continue;
            const double ts = static_cast<double>(ev.start_qpc - origin_qpc_) * to_us;
            const double dur = static_cast<double>(ev.end_qpc - ev.start_qpc) * to_us;
            if (!first) out << ",\n";
            first = false;
            out << std::format(
                "  {{\"name\":\"{}\",\"cat\":\"hoi4\",\"ph\":\"X\",\"pid\":1,\"tid\":{},\"ts\":{:.2f},\"dur\":{:.2f}}}",
                json_escape(ev.name), ev.tid, ts, dur);
        }
    }

    out << "\n]}\n";
    out.flush();
    return true;
}

} // namespace hoi4mt::profiling
