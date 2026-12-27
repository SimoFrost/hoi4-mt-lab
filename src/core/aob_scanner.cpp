#include "core/aob_scanner.hpp"

#include <windows.h>
#include <cstring>

namespace hoi4mt::core {

namespace {

int hex_nibble(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

} // namespace

std::optional<AobPattern> parse_aob_pattern(std::string_view pattern_str) {
    AobPattern out;
    out.bytes.reserve(pattern_str.size() / 3 + 1);
    out.mask.reserve(pattern_str.size() / 3 + 1);

    size_t i = 0;
    const size_t n = pattern_str.size();
    while (i < n) {
        while (i < n && (pattern_str[i] == ' ' || pattern_str[i] == '\t' || pattern_str[i] == '\r' || pattern_str[i] == '\n')) {
            ++i;
        }
        if (i >= n) break;

        if (pattern_str[i] == '?') {
            out.bytes.push_back(0);
            out.mask.push_back(0);
            ++i;
            if (i < n && pattern_str[i] == '?') {
                ++i;
            }
            continue;
        }

        if (i + 1 >= n) return std::nullopt;
        const int hi = hex_nibble(pattern_str[i]);
        const int lo = hex_nibble(pattern_str[i + 1]);
        if (hi < 0 || lo < 0) return std::nullopt;

        out.bytes.push_back(static_cast<uint8_t>((hi << 4) | lo));
        out.mask.push_back(1);
        i += 2;
    }

    if (out.bytes.empty()) return std::nullopt;
    return out;
}

AobMatchResult scan_buffer_unique(std::span<const uint8_t> buffer, uintptr_t base_addr, const AobPattern& pat) noexcept {
    AobMatchResult res{};
    const size_t pat_len = pat.bytes.size();
    if (pat_len == 0 || buffer.size() < pat_len) {
        return res;
    }

    // Pick anchor byte (first non-wildcard byte, preferring non-zero/non-common byte if possible)
    size_t anchor_idx = 0;
    bool has_anchor = false;
    for (size_t k = 0; k < pat_len; ++k) {
        if (pat.mask[k]) {
            anchor_idx = k;
            has_anchor = true;
            if (pat.bytes[k] != 0x00 && pat.bytes[k] != 0x48 && pat.bytes[k] != 0xFF) {
                break;
            }
        }
    }

    const uint8_t* data = buffer.data();
    const size_t limit = buffer.size() - pat_len;
    const uint8_t anchor_byte = has_anchor ? pat.bytes[anchor_idx] : 0;

    for (size_t pos = 0; pos <= limit; ) {
        if (has_anchor) {
            const void* found = std::memchr(data + pos + anchor_idx, anchor_byte, limit - pos + 1);
            if (!found) break;
            pos = static_cast<size_t>(static_cast<const uint8_t*>(found) - data) - anchor_idx;
        }

        bool matched = true;
        for (size_t k = 0; k < pat_len; ++k) {
            if (pat.mask[k] && data[pos + k] != pat.bytes[k]) {
                matched = false;
                break;
            }
        }

        if (matched) {
            if (res.match_count == 0) {
                res.address = base_addr + pos;
            }
            ++res.match_count;
            if (res.match_count > 1) {
                // Ambiguous match — no need to scan further.
                return res;
            }
        }
        ++pos;
    }

    return res;
}

std::optional<ModuleSection> get_module_section(void* module_handle, std::string_view section_name) noexcept {
    HMODULE mod = module_handle ? static_cast<HMODULE>(module_handle) : GetModuleHandleW(nullptr);
    if (!mod) return std::nullopt;

    const auto base = reinterpret_cast<uintptr_t>(mod);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return std::nullopt;

    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return std::nullopt;

    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        char name_buf[9]{};
        std::memcpy(name_buf, sec->Name, 8);
        if (section_name == name_buf) {
            const size_t sz = sec->Misc.VirtualSize ? sec->Misc.VirtualSize : sec->SizeOfRawData;
            return ModuleSection{ base + sec->VirtualAddress, sz };
        }
    }
    return std::nullopt;
}

AobMatchResult scan_main_text_unique(std::string_view pattern_str) noexcept {
    const auto pat = parse_aob_pattern(pattern_str);
    if (!pat) return {};

    const auto sec = get_module_section(nullptr, ".text");
    if (!sec) return {};

    return scan_buffer_unique(
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(sec->base), sec->size),
        sec->base,
        *pat);
}

} // namespace hoi4mt::core
