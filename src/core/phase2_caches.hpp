#pragma once

#include <atomic>
#include <array>
#include <cstdint>
#include <type_traits>

namespace hoi4mt::core {

inline constexpr uint64_t mix64(uint64_t x) noexcept {
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return x;
}

// Zero-lock, zero-allocation thread-local direct-mapped cache invalidated instantaneously
// by bumping a single 64-bit epoch counter.
template <typename ValueT, size_t CapacityPow2 = 4096>
class DirectMappedEpochCache {
    static_assert((CapacityPow2 & (CapacityPow2 - 1)) == 0, "CapacityPow2 must be a power of 2");
    static_assert(std::is_trivially_copyable_v<ValueT>);

public:
    struct Entry {
        uint64_t epoch = 0;
        uint64_t key_a = 0;
        uint64_t key_b = 0;
        ValueT value{};
    };

    bool lookup(uint64_t epoch, uint64_t key_a, uint64_t key_b, ValueT& out_value) const noexcept {
        const size_t idx = hash_index(key_a, key_b);
        const Entry& e = table_[idx];
        if (e.epoch == epoch && e.key_a == key_a && e.key_b == key_b) {
            out_value = e.value;
            return true;
        }
        return false;
    }

    void store(uint64_t epoch, uint64_t key_a, uint64_t key_b, ValueT value) noexcept {
        const size_t idx = hash_index(key_a, key_b);
        Entry& e = table_[idx];
        e.epoch = epoch;
        e.key_a = key_a;
        e.key_b = key_b;
        e.value = value;
    }

private:
    static size_t hash_index(uint64_t a, uint64_t b) noexcept {
        const uint64_t h = mix64(a ^ (b * 0x9e3779b97f4a7c15ULL));
        return static_cast<size_t>(h & (CapacityPow2 - 1));
    }

    std::array<Entry, CapacityPow2> table_{};
};

// Lock-free atomic open-addressed EMA duration table mapping uintptr_t (e.g. CAICore*)
// to smoothed execution cost in QPC ticks. Zero heap allocations, zero mutexes, supports
// up to ~3000 distinct nations across massive overhaul mods with O(1) probe.
template <size_t CapacityPow2 = 4096>
class AtomicEmaTable {
    static_assert((CapacityPow2 & (CapacityPow2 - 1)) == 0, "CapacityPow2 must be a power of 2");

public:
    void update(uintptr_t key, uint64_t sample_ticks) noexcept {
        if (key == 0) return;
        const size_t start = static_cast<size_t>(mix64(static_cast<uint64_t>(key)) & (CapacityPow2 - 1));
        for (size_t probe = 0; probe < 32; ++probe) {
            const size_t idx = (start + probe) & (CapacityPow2 - 1);
            uintptr_t cur = keys_[idx].load(std::memory_order_acquire);
            if (cur == key) {
                const uint64_t prev = ema_[idx].load(std::memory_order_relaxed);
                // Exponential moving average: 75% history + 25% latest sample
                const uint64_t next = (prev == 0) ? sample_ticks : ((prev * 3ULL + sample_ticks) >> 2);
                ema_[idx].store(next, std::memory_order_relaxed);
                return;
            }
            if (cur == 0) {
                uintptr_t expected = 0;
                if (keys_[idx].compare_exchange_strong(expected, key, std::memory_order_acq_rel)) {
                    ema_[idx].store(sample_ticks, std::memory_order_relaxed);
                    return;
                }
                if (expected == key) {
                    const uint64_t prev = ema_[idx].load(std::memory_order_relaxed);
                    const uint64_t next = (prev == 0) ? sample_ticks : ((prev * 3ULL + sample_ticks) >> 2);
                    ema_[idx].store(next, std::memory_order_relaxed);
                    return;
                }
            }
        }
    }

    [[nodiscard]] uint64_t get(uintptr_t key) const noexcept {
        if (key == 0) return 0;
        const size_t start = static_cast<size_t>(mix64(static_cast<uint64_t>(key)) & (CapacityPow2 - 1));
        for (size_t probe = 0; probe < 32; ++probe) {
            const size_t idx = (start + probe) & (CapacityPow2 - 1);
            const uintptr_t cur = keys_[idx].load(std::memory_order_acquire);
            if (cur == key) {
                return ema_[idx].load(std::memory_order_relaxed);
            }
            if (cur == 0) {
                return 0;
            }
        }
        return 0;
    }

private:
    std::array<std::atomic<uintptr_t>, CapacityPow2> keys_{};
    std::array<std::atomic<uint64_t>, CapacityPow2> ema_{};
};

} // namespace hoi4mt::core
