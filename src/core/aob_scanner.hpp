#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace hoi4mt::core {

struct AobPattern {
    std::vector<uint8_t> bytes;
    std::vector<uint8_t> mask; // 1 = exact match, 0 = wildcard
};

struct AobMatchResult {
    uintptr_t address = 0;
    size_t match_count = 0;

    [[nodiscard]] bool is_unique() const noexcept {
        return match_count == 1 && address != 0;
    }
};

struct ModuleSection {
    uintptr_t base = 0;
    size_t size = 0;
};

// Parses an IDA-style pattern string like "48 89 5C 24 ?? 57 48 83 EC 20".
std::optional<AobPattern> parse_aob_pattern(std::string_view pattern_str);

// Scans an arbitrary byte span and returns unique match info (stops counting after 2 hits).
AobMatchResult scan_buffer_unique(std::span<const uint8_t> buffer, uintptr_t base_addr, const AobPattern& pat) noexcept;

// Finds a named PE section (e.g. ".text") inside the given loaded module handle (nullptr = main executable).
std::optional<ModuleSection> get_module_section(void* module_handle, std::string_view section_name) noexcept;

// Convenience wrapper: scans main executable's ".text" section for a unique pattern match.
AobMatchResult scan_main_text_unique(std::string_view pattern_str) noexcept;

} // namespace hoi4mt::core
