#include "core/crash_guard.hpp"
#include "core/logger.hpp"

#include <windows.h>
#include <dbghelp.h>
#include <chrono>
#include <ctime>
#include <format>
#include <fstream>

namespace hoi4mt::core {

namespace {

using FnMiniDumpWriteDump = BOOL(WINAPI*)(
    HANDLE, DWORD, HANDLE, MINIDUMP_TYPE,
    PMINIDUMP_EXCEPTION_INFORMATION,
    PMINIDUMP_USER_STREAM_INFORMATION,
    PMINIDUMP_CALLBACK_INFORMATION);

std::string file_timestamp() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm_local{};
    localtime_s(&tm_local, &tt);
    return std::format("{:04d}{:02d}{:02d}_{:02d}{:02d}{:02d}",
        tm_local.tm_year + 1900, tm_local.tm_mon + 1, tm_local.tm_mday,
        tm_local.tm_hour, tm_local.tm_min, tm_local.tm_sec);
}

} // namespace

CrashGuard& CrashGuard::instance() noexcept {
    static CrashGuard inst;
    return inst;
}

CrashGuard::SessionState CrashGuard::read_state_file(const std::filesystem::path& state_file) {
    SessionState state{};
    std::ifstream in(state_file);
    if (!in.is_open()) return state;

    std::string line;
    while (std::getline(in, line)) {
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq);
        const std::string val = line.substr(eq + 1);
        try {
            if (key == "dirty") {
                state.dirty = (std::stoi(val) != 0);
            } else if (key == "consecutive_crashes") {
                state.consecutive_crashes = std::stoi(val);
            }
        } catch (...) {
        }
    }
    return state;
}

void CrashGuard::write_state_file(const std::filesystem::path& state_file, const SessionState& state) {
    std::error_code ec;
    if (state_file.has_parent_path()) {
        std::filesystem::create_directories(state_file.parent_path(), ec);
    }
    std::ofstream out(state_file, std::ios::out | std::ios::trunc);
    if (out.is_open()) {
        out << "dirty=" << (state.dirty ? 1 : 0) << "\n";
        out << "consecutive_crashes=" << state.consecutive_crashes << "\n";
        out.flush();
    }
}

bool CrashGuard::begin_session(const std::filesystem::path& output_dir, int crash_threshold) {
    output_dir_ = output_dir;
    state_file_ = output_dir / "session_state.txt";

    std::error_code ec;
    std::filesystem::create_directories(output_dir_, ec);

    SessionState st = read_state_file(state_file_);
    if (st.dirty) {
        st.consecutive_crashes += 1;
    }

    consecutive_crashes_.store(st.consecutive_crashes, std::memory_order_relaxed);
    if (st.consecutive_crashes >= crash_threshold) {
        safe_mode_.store(true, std::memory_order_relaxed);
        // Reset counter so after user inspects or adjusts config, next launch can retry cleanly
        write_state_file(state_file_, SessionState{ false, 0 });
        return true;
    }

    safe_mode_.store(false, std::memory_order_relaxed);
    write_state_file(state_file_, SessionState{ true, st.consecutive_crashes });

    prev_filter_ = reinterpret_cast<void*>(
        SetUnhandledExceptionFilter(reinterpret_cast<LPTOP_LEVEL_EXCEPTION_FILTER>(&CrashGuard::unhandled_exception_filter)));
    return false;
}

void CrashGuard::register_active_hook(std::string name) {
    std::lock_guard lock(info_mutex_);
    active_hooks_.push_back(std::move(name));
}

void CrashGuard::set_topology_summary(std::string summary) {
    std::lock_guard lock(info_mutex_);
    topology_summary_ = std::move(summary);
}

void CrashGuard::mark_stable() {
    if (safe_mode_.load(std::memory_order_relaxed) || clean_shutdown_.load(std::memory_order_relaxed)) {
        return;
    }
    consecutive_crashes_.store(0, std::memory_order_relaxed);
    write_state_file(state_file_, SessionState{ true, 0 });
}

void CrashGuard::mark_clean_shutdown() {
    if (clean_shutdown_.exchange(true)) return;
    if (!state_file_.empty()) {
        write_state_file(state_file_, SessionState{ false, 0 });
    }
}

void CrashGuard::write_crash_artifacts(void* exception_pointers) {
    auto* ep = static_cast<EXCEPTION_POINTERS*>(exception_pointers);
    const std::string ts = file_timestamp();
    const auto dmp_path = output_dir_ / std::format("crash_{}.dmp", ts);
    const auto txt_path = output_dir_ / std::format("crash_{}.txt", ts);

    // 1. Write Minidump via dynamic dbghelp.dll
    if (HMODULE dbghelp = LoadLibraryW(L"dbghelp.dll")) {
        auto pMiniDump = reinterpret_cast<FnMiniDumpWriteDump>(GetProcAddress(dbghelp, "MiniDumpWriteDump"));
        if (pMiniDump) {
            HANDLE hFile = CreateFileW(dmp_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hFile != INVALID_HANDLE_VALUE) {
                MINIDUMP_EXCEPTION_INFORMATION mei{};
                mei.ThreadId = GetCurrentThreadId();
                mei.ExceptionPointers = ep;
                mei.ClientPointers = FALSE;
                pMiniDump(GetCurrentProcess(), GetCurrentProcessId(), hFile,
                    static_cast<MINIDUMP_TYPE>(MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory),
                    ep ? &mei : nullptr, nullptr, nullptr);
                CloseHandle(hFile);
            }
        }
        FreeLibrary(dbghelp);
    }

    // 2. Write human-readable crash report
    std::ofstream out(txt_path, std::ios::out | std::ios::trunc);
    if (out.is_open()) {
        out << "=== HOI4-MT Crash Report ===\n";
        out << "Timestamp: " << ts << "\n";
        out << "Thread ID: " << GetCurrentThreadId() << "\n";
        if (ep && ep->ExceptionRecord) {
            const auto code = ep->ExceptionRecord->ExceptionCode;
            const auto addr = reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress);
            const auto exe_base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
            out << std::format("ExceptionCode: {:#010x}\n", code);
            out << std::format("ExceptionAddress: {:#018x}\n", addr);
            if (addr >= exe_base) {
                out << std::format("hoi4.exe RVA: {:#010x}\n", addr - exe_base);
            }
            HMODULE faulting_mod = nullptr;
            if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   reinterpret_cast<LPCWSTR>(addr), &faulting_mod) && faulting_mod) {
                wchar_t mod_path[MAX_PATH]{};
                GetModuleFileNameW(faulting_mod, mod_path, MAX_PATH);
                const auto mod_base = reinterpret_cast<uintptr_t>(faulting_mod);
                std::filesystem::path mp(mod_path);
                out << std::format("Faulting Module: {} (+{:#x})\n", mp.filename().string(), addr - mod_base);
            }
        }
        {
            std::lock_guard lock(info_mutex_);
            out << "Topology: " << topology_summary_ << "\n";
            out << "Active Hooks (" << active_hooks_.size() << "):\n";
            for (const auto& h : active_hooks_) {
                out << "  - " << h << "\n";
            }
        }
        out.flush();
    }
}

long __stdcall CrashGuard::unhandled_exception_filter(void* exception_pointers) {
    auto& self = instance();
    self.write_crash_artifacts(exception_pointers);
    log_error("Unhandled SEH exception captured! Minidump & crash report written to output directory.");

    if (self.prev_filter_) {
        auto prev = reinterpret_cast<LPTOP_LEVEL_EXCEPTION_FILTER>(self.prev_filter_);
        return prev(static_cast<EXCEPTION_POINTERS*>(exception_pointers));
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

} // namespace hoi4mt::core
