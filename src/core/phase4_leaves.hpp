#pragma once

#include <immintrin.h>
#include <intrin.h>

#include <array>
#include <cstddef>
#include <cstdint>

namespace hoi4mt::core {

// Runtime CPUID + OSXSAVE AVX2 check.
// All baseline code uses SSE2 only; AVX2 helpers are isolated in __declspec(noinline) functions
// and invoked ONLY when cpu_has_avx2() returns true (zero illegal-instruction crashes on old CPUs).
[[nodiscard]] inline bool cpu_has_avx2() noexcept {
    static const bool supported = []() noexcept -> bool {
        int regs[4]{};
        __cpuid(regs, 0);
        if (regs[0] < 7) return false;
        __cpuid(regs, 1);
        const bool has_osxsave = (regs[2] & (1 << 27)) != 0;
        const bool has_avx     = (regs[2] & (1 << 28)) != 0;
        if (!has_osxsave || !has_avx) return false;
        const unsigned long long xcr0 = _xgetbv(0);
        if ((xcr0 & 0x6ULL) != 0x6ULL) return false; // XMM + YMM OS state enabled
        __cpuidex(regs, 7, 0);
        return (regs[1] & (1 << 5)) != 0; // AVX2 bit
    }();
    return supported;
}

// Zero-lock, compact 16-byte-slot (L1-resident) exact memoization cache for pure deterministic math
// (CFixedPoint::SqrtCore). Uses key == 0 as empty sentinel (callers only insert keys > 1).
// Guarantees 100.000% 0-LSB bit-exactness!
template <typename KeyT, typename ValT, size_t Capacity = 1024>
class ExactMathMemoCache {
    static_assert((Capacity & (Capacity - 1)) == 0 && Capacity >= 16, "Capacity must be a power of 2 >= 16");

    static constexpr unsigned compute_shift(size_t cap) noexcept {
        unsigned bits = 0;
        while ((size_t{ 1 } << bits) < cap) ++bits;
        return 64u - bits;
    }
    static constexpr unsigned kHashShift = compute_shift(Capacity);

public:
    struct Slot {
        KeyT key{};
        ValT val{};
    };

    [[nodiscard]] bool lookup(KeyT key, ValT& out_val) const noexcept {
        const size_t idx = hash_key(key);
        const auto& s = slots_[idx];
        if (s.key == key) {
            out_val = s.val;
            return true;
        }
        return false;
    }

    void store(KeyT key, ValT val) noexcept {
        const size_t idx = hash_key(key);
        auto& s = slots_[idx];
        s.key = key;
        s.val = val;
    }

private:
    static inline size_t hash_key(KeyT k) noexcept {
        // Fibonacci multiplicative hash (top bits stay uniform even for multiples of 1000 / 100000!)
        return static_cast<size_t>((static_cast<uint64_t>(k) * 0x9E3779B97F4A7C15ULL) >> kHashShift);
    }

    std::array<Slot, Capacity> slots_{};
};

// Exact 16-byte layout of HOI4 CModifier::m_Values element (verified in 0x005a68b0).
struct ModifierEntry16 {
    uint32_t id;
    uint32_t pad;
    int64_t value;
};
static_assert(sizeof(ModifierEntry16) == 16);

// Ultra-fast inline O(1) bounds-reject + branchless CMOV lower_bound (0-LSB bit-exact even with duplicate keys).
// Avoids non-inlined AVX2 transitions, vzeroupper stalls, and strided 2-cache-line SIMD gathers.
[[nodiscard]] inline const ModifierEntry16* modifier_find_entry_branchless(
    const ModifierEntry16* arr, int32_t n, uint32_t target_id) noexcept {

    if (n <= 0 || !arr) return nullptr;
    if (target_id < arr[0].id || target_id > arr[n - 1].id) {
        return nullptr;
    }
    if (n <= 4) {
        if (arr[0].id == target_id) return &arr[0];
        if (n > 1 && arr[1].id == target_id) return &arr[1];
        if (n > 2 && arr[2].id == target_id) return &arr[2];
        if (n > 3 && arr[3].id == target_id) return &arr[3];
        return nullptr;
    }

    const ModifierEntry16* base = arr;
    size_t len = static_cast<size_t>(n);
    while (len > 1) {
        const size_t half = len >> 1;
        base += (base[half].id < target_id) ? half : 0;
        len -= half;
    }
    if (base->id < target_id) {
        ++base;
    }
    return (base < arr + n && base->id == target_id) ? base : nullptr;
}

// Baseline SSE2 4-wide linear scan for small sorted ModifierEntry16 arrays + branchless binary search for large arrays.
[[nodiscard]] inline const ModifierEntry16* modifier_find_entry_sse2(
    const ModifierEntry16* arr, int32_t n, uint32_t target_id) noexcept {

    if (n <= 0 || !arr) return nullptr;
    // Fast O(1) bounds reject (eliminates the majority of empty/absent modifier queries!)
    if (target_id < arr[0].id || target_id > arr[n - 1].id) {
        return nullptr;
    }

    int32_t lo = 0;
    int32_t hi = n;
    // Narrow large arrays down to <= 16 entries with branchless binary search
    while (hi - lo > 16) {
        const int32_t mid = lo + ((hi - lo) >> 1);
        if (arr[mid].id < target_id) {
            lo = mid + 1;
        } else {
            hi = mid + 1; // keep mid in [lo, hi)
        }
    }

    const __m128i needle = _mm_set1_epi32(static_cast<int>(target_id));
    int32_t i = lo;
    for (; i + 4 <= hi; i += 4) {
        if (arr[i].id > target_id) return nullptr;
        const __m128i keys = _mm_set_epi32(
            static_cast<int>(arr[i + 3].id),
            static_cast<int>(arr[i + 2].id),
            static_cast<int>(arr[i + 1].id),
            static_cast<int>(arr[i].id));
        const int mask = _mm_movemask_ps(_mm_castsi128_ps(_mm_cmpeq_epi32(keys, needle)));
        if (mask != 0) {
            unsigned long bit = 0;
            _BitScanForward(&bit, static_cast<unsigned long>(mask));
            return &arr[i + static_cast<int32_t>(bit)];
        }
    }
    for (; i < hi; ++i) {
        if (arr[i].id == target_id) return &arr[i];
        if (arr[i].id > target_id) return nullptr;
    }
    return nullptr;
}

#ifdef _MSC_VER
__declspec(noinline)
#endif
[[nodiscard]] inline const ModifierEntry16* modifier_find_entry_avx2(
    const ModifierEntry16* arr, int32_t n, uint32_t target_id) noexcept {

    if (n <= 0 || !arr) return nullptr;
    if (target_id < arr[0].id || target_id > arr[n - 1].id) {
        return nullptr;
    }

    int32_t lo = 0;
    int32_t hi = n;
    while (hi - lo > 32) {
        const int32_t mid = lo + ((hi - lo) >> 1);
        if (arr[mid].id < target_id) {
            lo = mid + 1;
        } else {
            hi = mid + 1;
        }
    }

    const __m256i needle = _mm256_set1_epi32(static_cast<int>(target_id));
    int32_t i = lo;
    for (; i + 8 <= hi; i += 8) {
        if (arr[i].id > target_id) return nullptr;
        const __m256i keys = _mm256_set_epi32(
            static_cast<int>(arr[i + 7].id),
            static_cast<int>(arr[i + 6].id),
            static_cast<int>(arr[i + 5].id),
            static_cast<int>(arr[i + 4].id),
            static_cast<int>(arr[i + 3].id),
            static_cast<int>(arr[i + 2].id),
            static_cast<int>(arr[i + 1].id),
            static_cast<int>(arr[i].id));
        const int mask = _mm256_movemask_ps(_mm256_castsi256_ps(_mm256_cmpeq_epi32(keys, needle)));
        if (mask != 0) {
            unsigned long bit = 0;
            _BitScanForward(&bit, static_cast<unsigned long>(mask));
            return &arr[i + static_cast<int32_t>(bit)];
        }
    }
    for (; i < hi; ++i) {
        if (arr[i].id == target_id) return &arr[i];
        if (arr[i].id > target_id) return nullptr;
    }
    return nullptr;
}

// Exact ASCII-only lowercase FNV-1a 32-bit matching 0x233bd92..0x233bdcb (folds ONLY 'A'..'Z' -> 'a'..'z').
[[nodiscard]] inline uint32_t fnv1a_ascii_lower_32(const char* s, size_t len) noexcept {
    uint32_t h = 0x811c9dc5u;
    size_t i = 0;
    auto fold = [](uint8_t c) noexcept -> uint32_t {
        return (static_cast<uint8_t>(c - 0x41u) <= 25u) ? static_cast<uint32_t>(c + 0x20u) : static_cast<uint32_t>(c);
    };
    for (; i + 4 <= len; i += 4) {
        h = (h ^ fold(static_cast<uint8_t>(s[i])))     * 0x01000193u;
        h = (h ^ fold(static_cast<uint8_t>(s[i + 1]))) * 0x01000193u;
        h = (h ^ fold(static_cast<uint8_t>(s[i + 2]))) * 0x01000193u;
        h = (h ^ fold(static_cast<uint8_t>(s[i + 3]))) * 0x01000193u;
    }
    for (; i < len; ++i) {
        h = (h ^ fold(static_cast<uint8_t>(s[i]))) * 0x01000193u;
    }
    return h;
}

// Exact ASCII case-insensitive equality (folds ONLY 'A'..'Z' -> 'a'..'z', matching _strnicmp C locale).
[[nodiscard]] inline bool ascii_ieq_sse2(const char* a, const char* b, size_t len) noexcept {
    size_t i = 0;
    if (len >= 16) {
        const __m128i low_a  = _mm_set1_epi8('A' - 1);
        const __m128i high_z = _mm_set1_epi8('Z' + 1);
        const __m128i bit20  = _mm_set1_epi8(0x20);
        for (; i + 16 <= len; i += 16) {
            const __m128i va = _mm_loadu_si128(reinterpret_cast<const __m128i*>(a + i));
            const __m128i vb = _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + i));
            const __m128i ma = _mm_and_si128(_mm_cmpgt_epi8(va, low_a), _mm_cmpgt_epi8(high_z, va));
            const __m128i mb = _mm_and_si128(_mm_cmpgt_epi8(vb, low_a), _mm_cmpgt_epi8(high_z, vb));
            const __m128i la = _mm_or_si128(va, _mm_and_si128(ma, bit20));
            const __m128i lb = _mm_or_si128(vb, _mm_and_si128(mb, bit20));
            if (_mm_movemask_epi8(_mm_cmpeq_epi8(la, lb)) != 0xFFFF) {
                return false;
            }
        }
    }
    for (; i < len; ++i) {
        uint8_t ca = static_cast<uint8_t>(a[i]);
        uint8_t cb = static_cast<uint8_t>(b[i]);
        if (ca != cb) {
            if (static_cast<uint8_t>(ca - 0x41u) <= 25u) ca += 0x20u;
            if (static_cast<uint8_t>(cb - 0x41u) <= 25u) cb += 0x20u;
            if (ca != cb) return false;
        }
    }
    return true;
}

#ifdef _MSC_VER
__declspec(noinline)
#endif
[[nodiscard]] inline bool ascii_ieq_avx2(const char* a, const char* b, size_t len) noexcept {
    size_t i = 0;
    if (len >= 32) {
        const __m256i low_a  = _mm256_set1_epi8('A' - 1);
        const __m256i high_z = _mm256_set1_epi8('Z' + 1);
        const __m256i bit20  = _mm256_set1_epi8(0x20);
        for (; i + 32 <= len; i += 32) {
            const __m256i va = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(a + i));
            const __m256i vb = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(b + i));
            const __m256i ma = _mm256_and_si256(_mm256_cmpgt_epi8(va, low_a), _mm256_cmpgt_epi8(high_z, va));
            const __m256i mb = _mm256_and_si256(_mm256_cmpgt_epi8(vb, low_a), _mm256_cmpgt_epi8(high_z, vb));
            const __m256i la = _mm256_or_si256(va, _mm256_and_si256(ma, bit20));
            const __m256i lb = _mm256_or_si256(vb, _mm256_and_si256(mb, bit20));
            if (_mm256_movemask_epi8(_mm256_cmpeq_epi8(la, lb)) != -1) {
                return false;
            }
        }
    }
    return ascii_ieq_sse2(a + i, b + i, len - i);
}

} // namespace hoi4mt::core
