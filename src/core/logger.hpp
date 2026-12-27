#pragma once

#include <filesystem>
#include <format>
#include <mutex>
#include <fstream>
#include <string>
#include <string_view>

namespace hoi4mt::core {

enum class LogLevel : int {
    Debug = 0,
    Info = 1,
    Warn = 2,
    Error = 3,
};

class Logger {
public:
    static Logger& instance() noexcept;

    void init(const std::filesystem::path& log_file, LogLevel level);
    void set_level(LogLevel level) noexcept;
    void shutdown();

    void log_raw(LogLevel level, std::string_view msg);

    template <typename... Args>
    void log(LogLevel level, std::format_string<Args...> fmt, Args&&... args) {
        if (static_cast<int>(level) < static_cast<int>(level_)) {
            return;
        }
        try {
            log_raw(level, std::format(fmt, std::forward<Args>(args)...));
        } catch (...) {
            log_raw(LogLevel::Error, "[logger] format error");
        }
    }

    static LogLevel parse_level(std::string_view text) noexcept;

private:
    Logger() = default;
    std::mutex mutex_;
    std::ofstream file_;
    LogLevel level_ = LogLevel::Info;
    bool initialized_ = false;
};

template <typename... Args>
inline void log_debug(std::format_string<Args...> fmt, Args&&... args) {
    Logger::instance().log(LogLevel::Debug, fmt, std::forward<Args>(args)...);
}

template <typename... Args>
inline void log_info(std::format_string<Args...> fmt, Args&&... args) {
    Logger::instance().log(LogLevel::Info, fmt, std::forward<Args>(args)...);
}

template <typename... Args>
inline void log_warn(std::format_string<Args...> fmt, Args&&... args) {
    Logger::instance().log(LogLevel::Warn, fmt, std::forward<Args>(args)...);
}

template <typename... Args>
inline void log_error(std::format_string<Args...> fmt, Args&&... args) {
    Logger::instance().log(LogLevel::Error, fmt, std::forward<Args>(args)...);
}

} // namespace hoi4mt::core
