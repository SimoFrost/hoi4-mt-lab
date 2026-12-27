#include "core/conflict_guard.hpp"

#include <windows.h>

#include <array>
#include <cstdint>

namespace hoi4mt::core {

namespace {

constexpr std::array<const wchar_t*, 2> kKnownConflictingDlls = {
    L"hoi4_perf_accel.dll",
    L"hoi4_perf.dll",
};

} // namespace

ConflictCheckResult detect_conflicting_perf_plugins(
    const std::filesystem::path& game_dir,
    bool check_loaded_modules) {

    ConflictCheckResult res{};
    std::error_code ec;

    // 1. Check <game_dir>\plugins\<known_dll> and <game_dir>\<known_dll>
    const auto plugins_dir = game_dir / L"plugins";
    for (const wchar_t* dll_name : kKnownConflictingDlls) {
        const auto in_plugins = plugins_dir / dll_name;
        if (std::filesystem::exists(in_plugins, ec)) {
            res.conflict_found = true;
            res.conflicting_name = in_plugins.filename().string();
            res.detail = "Detected conflicting native plugin on disk: " + in_plugins.string();
            return res;
        }
        const auto in_root = game_dir / dll_name;
        if (std::filesystem::exists(in_root, ec)) {
            res.conflict_found = true;
            res.conflicting_name = in_root.filename().string();
            res.detail = "Detected conflicting native plugin on disk: " + in_root.string();
            return res;
        }
    }

    // 2. Check if already loaded in current process memory
    if (check_loaded_modules) {
        for (const wchar_t* dll_name : kKnownConflictingDlls) {
            if (GetModuleHandleW(dll_name) != nullptr) {
                res.conflict_found = true;
                res.conflicting_name = std::filesystem::path(dll_name).string();
                res.detail = "Detected conflicting native plugin loaded in process: " + res.conflicting_name;
                return res;
            }
        }
    }

    return res;
}

bool is_prologue_already_hooked(const void* fn_addr) noexcept {
    if (!fn_addr) return false;
    const auto* b = static_cast<const uint8_t*>(fn_addr);
    // 5-byte relative JMP (E9 xx xx xx xx) or 6-byte RIP-relative indirect JMP (FF 25 xx xx xx xx)
    if (b[0] == 0xE9) return true;
    if (b[0] == 0xFF && b[1] == 0x25) return true;
    // 12-byte mov rax, imm64; jmp rax (48 B8 ... FF E0)
    if (b[0] == 0x48 && b[1] == 0xB8 && b[10] == 0xFF && b[11] == 0xE0) return true;
    return false;
}

} // namespace hoi4mt::core
