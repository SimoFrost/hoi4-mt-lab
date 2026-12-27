#pragma once

#include <filesystem>
#include <string>

namespace hoi4mt::core {

struct ConflictCheckResult {
    bool conflict_found = false;
    std::string conflicting_name;
    std::string detail;
};

// Checks for known conflicting native HOI4 performance DLL plugins (e.g., hoi4_perf_accel.dll)
// that run an independent mimalloc heap or colliding engine hooks.
[[nodiscard]] ConflictCheckResult detect_conflicting_perf_plugins(
    const std::filesystem::path& game_dir,
    bool check_loaded_modules = true);

// Checks whether a target function prologue already starts with an inline hook jump
// (e.g., E9 rel32 JMP or FF 25 [rip+disp32] indirect JMP), indicating another native patcher
// already hooked this exact function.
[[nodiscard]] bool is_prologue_already_hooked(const void* fn_addr) noexcept;

} // namespace hoi4mt::core
