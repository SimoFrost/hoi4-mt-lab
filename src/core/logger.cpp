#include "core/logger.hpp"

#include <windows.h>
#include <algorithm>
#include <chrono>
#include <ctime>

namespace hoi4mt::core {

namespace {

const char* level_tag(LogLevel level) noexcept {
    switch (level) {
        case LogLevel::Debug: return "DEBUG";
        case LogLevel::Info:  return "INFO ";
        case LogLevel::Warn:  return "WARN ";
        case LogLevel::Error: return "ERROR";
    }
    return "INFO ";
}

std::string format_timestamp() {
    const auto now = std::chrono::system_clock::now();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        now.time_since_epoch()) % 1000;
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm_local{};
    localtime_s(&tm_local, &tt);
    return std::format("{:04d}-{:02d}-{:02d} {:02d}:{:02d}:{:02d}.{:03d}",
        tm_local.tm_year + 1900, tm_local.tm_mon + 1, tm_local.tm_mday,
        tm_local.tm_hour, tm_local.tm_min, tm_local.tm_sec,
        static_cast<int>(ms.count()));
}

} // namespace

Logger& Logger::instance() noexcept {
    static Logger inst;
    return inst;
}

void Logger::init(const std::filesystem::path& log_file, LogLevel level) {
    std::lock_guard lock(mutex_);
    level_ = level;
    std::error_code ec;
    if (log_file.has_parent_path()) {
        std::filesystem::create_directories(log_file.parent_path(), ec);
    }
    if (file_.is_open()) {
        file_.close();
    }
    file_.open(log_file, std::ios::out | std::ios::trunc);
    initialized_ = file_.is_open();
}

void Logger::set_level(LogLevel level) noexcept {
    level_ = level;
}

void Logger::shutdown() {
    std::lock_guard lock(mutex_);
    if (file_.is_open()) {
        file_.flush();
        file_.close();
    }
    initialized_ = false;
}

void Logger::log_raw(LogLevel level, std::string_view msg) {
    if (static_cast<int>(level) < static_cast<int>(level_)) {
        return;
    }
    const DWORD tid = GetCurrentThreadId();
    const std::string line = std::format("[{}] [{}] [T:{:5}] {}\n",
        format_timestamp(), level_tag(level), tid, msg);

    std::lock_guard lock(mutex_);
    if (initialized_ && file_.is_open()) {
        file_ << line;
        file_.flush();
    }
    OutputDebugStringA(line.c_str());
}

LogLevel Logger::parse_level(std::string_view text) noexcept {
    std::string lower(text);
    std::transform(lower.begin(), lower.end(), lower.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lower == "debug") return LogLevel::Debug;
    if (lower == "warn" || lower == "warning") return LogLevel::Warn;
    if (lower == "error") return LogLevel::Error;
    return LogLevel::Info;
}

} // namespace hoi4mt::core
