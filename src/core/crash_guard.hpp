#pragma once

#include <atomic>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

namespace hoi4mt::core {

class CrashGuard {
public:
    static CrashGuard& instance() noexcept;

    // Evaluates prior crash state, writes dirty marker for current session,
    // and installs SEH unhandled exception handler.
    // Returns true if Safe Mode was triggered (consecutive crashes >= threshold).
    bool begin_session(const std::filesystem::path& output_dir, int crash_threshold);

    // Records which hooks are currently active so crash reports list exact blame context.
    void register_active_hook(std::string name);
    void set_topology_summary(std::string summary);

    // Resets consecutive crash counter after stable uptime.
    void mark_stable();

    // Clears dirty flag on clean process exit.
    void mark_clean_shutdown();

    [[nodiscard]] bool is_safe_mode() const noexcept { return safe_mode_.load(std::memory_order_relaxed); }
    [[nodiscard]] int consecutive_crashes() const noexcept { return consecutive_crashes_.load(std::memory_order_relaxed); }

    // Exposed for unit tests to test state machine without altering process exception filter.
    struct SessionState {
        bool dirty = false;
        int consecutive_crashes = 0;
    };
    static SessionState read_state_file(const std::filesystem::path& state_file);
    static void write_state_file(const std::filesystem::path& state_file, const SessionState& state);

private:
    CrashGuard() = default;
    void write_crash_artifacts(void* exception_pointers);

    static long __stdcall unhandled_exception_filter(void* exception_pointers);

    std::filesystem::path output_dir_;
    std::filesystem::path state_file_;
    std::atomic<bool> safe_mode_{ false };
    std::atomic<int> consecutive_crashes_{ 0 };
    std::atomic<bool> clean_shutdown_{ false };
    std::mutex info_mutex_;
    std::vector<std::string> active_hooks_;
    std::string topology_summary_;
    void* prev_filter_ = nullptr;
};

} // namespace hoi4mt::core
