#include "hooks/phase4_leaf_hooks.hpp"
#include "hooks/signatures.hpp"
#include "core/aob_scanner.hpp"
#include "core/crash_guard.hpp"
#include "core/logger.hpp"
#include "core/offset_resolver.hpp"
#include "core/phase4_leaves.hpp"

#include <safetyhook.hpp>
#include <windows.h>

#include <atomic>
#include <cstdint>

namespace hoi4mt::hooks {

namespace {

// Exact HOI4 layouts verified in disassembly:
struct Hoi4ModifierArray {
    const core::ModifierEntry16* data; // +0x00
    int32_t capacity;                  // +0x08
    int32_t size;                      // +0x0C
};
static_assert(offsetof(Hoi4ModifierArray, size) == 0x0C);

struct Hoi4StringView {
    const char* data; // +0x00
    size_t len;       // +0x08
};

struct Hoi4MsvcString {
    union {
        char buf[16];
        const char* ptr;
    };
    size_t len; // +0x10
    size_t cap; // +0x18

    [[nodiscard]] const char* c_str() const noexcept {
        return (cap > 15) ? ptr : buf;
    }
};
static_assert(sizeof(Hoi4MsvcString) == 0x20);

struct Hoi4VarMapBucket48 {
    uint32_t reserved0;  // +0x00
    uint8_t  psl;        // +0x04 (0 = empty, >= 1 = Robin Hood probe distance)
    uint8_t  pad[3];     // +0x05
    Hoi4MsvcString key;  // +0x08..+0x27
    void* value;         // +0x28
};
static_assert(sizeof(Hoi4VarMapBucket48) == 0x30);
static_assert(offsetof(Hoi4VarMapBucket48, value) == 0x28);

SafetyHookInline g_hook_fixed_sqrt_int;
SafetyHookInline g_hook_modifier_getvalue;
SafetyHookInline g_hook_varmap_find;

bool g_use_avx2 = false;
core::ModifierDefLayout g_mod_layout{};

// Shared read-only flat LUT for CFixedPoint::SqrtInt(0..65535), populated ONCE at startup
// using HOI4's own SqrtInt -> 100.000% 0-LSB bit-exact, ZERO TLS, ZERO hashing, ZERO dirty lines!
// (CFixedPoint::SqrtCore memoization was empirically dropped after A/B ablation proved 14% hit rate & +2.8ms DayP99.)
constexpr uint32_t kSqrtIntLutSize = 65536u;
alignas(64) int64_t g_sqrt_int_lut[kSqrtIntLutSize]{};
bool g_sqrt_int_lut_ready = false;

// Padded + thread_local-batched telemetry counters (ONLY on low-frequency paths to keep hot paths zero-TLS!)
alignas(64) std::atomic<uint64_t> g_mod_fallback{ 0 };
alignas(64) std::atomic<uint64_t> g_vmap_hits{ 0 };
alignas(64) std::atomic<uint64_t> g_vmap_misses{ 0 };

thread_local uint64_t tl_vm_hits = 0, tl_vm_miss = 0;

int64_t* __fastcall detour_fixed_sqrt_int(int64_t* out, int32_t d2) {
    // Single unsigned compare covers both d2 >= 0 AND d2 < 65536 (ZERO TLS, ZERO hashing, 1 RO load!)
    if (static_cast<uint32_t>(d2) < kSqrtIntLutSize) {
        *out = g_sqrt_int_lut[static_cast<uint32_t>(d2)];
        return out;
    }
    if (d2 <= 0) {
        *out = 0;
        return out;
    }
    return g_hook_fixed_sqrt_int.unsafe_call<int64_t*>(out, d2);
}

int64_t* __fastcall detour_modifier_getvalue(const Hoi4ModifierArray* self, int64_t* out, uint32_t mod_id) {
    const int32_t n = self->size;
    if (n <= 0) {
        *out = 0;
        return out;
    }

    // Inline O(1) bounds reject + branchless CMOV lower_bound (ZERO TLS, ZERO noinline call, ZERO vzeroupper!)
    const core::ModifierEntry16* entry = core::modifier_find_entry_branchless(self->data, n, mod_id);
    if (!entry) {
        *out = 0;
        return out;
    }

    // Check CModifierDef table (auto-resolved via Zydis at startup)
    const auto defs_base = *reinterpret_cast<const uintptr_t*>(g_mod_layout.defs_global_ptr_addr);
    if (defs_base != 0) {
        const uintptr_t def_addr = defs_base + static_cast<uintptr_t>(mod_id) * g_mod_layout.def_stride;
        const uint32_t dlc_mask = *reinterpret_cast<const uint32_t*>(def_addr + g_mod_layout.dlc_mask_off);
        if (dlc_mask == 0) {
            const uint32_t flags = *reinterpret_cast<const uint32_t*>(def_addr + g_mod_layout.flags_off);
            int64_t val = entry->value;
            if ((flags & 0x10u) != 0) {
                if (val < 0) val = 0;
                else if (val > 100000) val = 100000;
            }
            *out = val;
            return out;
        }
    }

    // Rare DLC-gated modifier def -> delegate cleanly to original
    g_mod_fallback.fetch_add(1, std::memory_order_relaxed);
    return g_hook_modifier_getvalue.unsafe_call<int64_t*>(self, out, mod_id);
}

void* __fastcall detour_varmap_find(const void* map_ptr, const Hoi4StringView* key) {
    const auto base = reinterpret_cast<uintptr_t>(map_ptr);
    const auto* buckets = *reinterpret_cast<const Hoi4VarMapBucket48* const*>(base + 0x20);
    if (!buckets) return nullptr;
    const int32_t mask = *reinterpret_cast<const int32_t*>(base + 0x2C);
    const uint8_t max_psl = *reinterpret_cast<const uint8_t*>(base + 0x30);

    const uint32_t hash = core::fnv1a_ascii_lower_32(key->data, static_cast<size_t>(static_cast<int32_t>(key->len)));
    const int32_t slot = static_cast<int32_t>(static_cast<int64_t>(static_cast<int32_t>(hash)) & static_cast<int64_t>(mask));

    const Hoi4VarMapBucket48* cur = buckets + slot;
    uint8_t dist = 1;
    if (cur->psl < dist) {
        if ((++tl_vm_miss & 0xFFFu) == 0) g_vmap_misses.fetch_add(4096, std::memory_order_relaxed);
        return nullptr;
    }

    const size_t key_len = key->len;
    const char* key_data = key->data;
    const Hoi4VarMapBucket48* end_sentinel = buckets + (static_cast<int64_t>(mask) + static_cast<int64_t>(max_psl) + 1);

    do {
        if (cur->key.len == key_len) {
            const char* entry_str = cur->key.c_str();
            // Only invoke __declspec(noinline) AVX2 for strings >= 32 bytes; short strings stay inline SSE2/scalar!
            const bool eq = (g_use_avx2 && key_len >= 32)
                ? core::ascii_ieq_avx2(entry_str, key_data, key_len)
                : core::ascii_ieq_sse2(entry_str, key_data, key_len);
            if (eq) {
                if (cur == end_sentinel) {
                    if ((++tl_vm_miss & 0xFFFu) == 0) g_vmap_misses.fetch_add(4096, std::memory_order_relaxed);
                    return nullptr;
                }
                if ((++tl_vm_hits & 0xFFFu) == 0) g_vmap_hits.fetch_add(4096, std::memory_order_relaxed);
                return cur->value;
            }
        }
        ++cur;
        ++dist;
    } while (dist <= cur->psl);

    if ((++tl_vm_miss & 0xFFFu) == 0) g_vmap_misses.fetch_add(4096, std::memory_order_relaxed);
    return nullptr;
}

} // namespace

void install_phase4_leaf_hooks(const core::Phase4Config& cfg) {
    g_use_avx2 = core::cpu_has_avx2();
    const auto exe_base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));

    core::log_info("[Phase4B] Runtime CPUID dispatch selected: {}", g_use_avx2 ? "AVX2 (256-bit)" : "SSE2 (128-bit baseline)");

    auto try_hook = [&](const char* name, const char* sig, void* detour, SafetyHookInline& slot) {
        const auto m = core::scan_main_text_unique(sig);
        if (!m.is_unique()) {
            core::log_warn("[Phase4B] AOB mismatch for {} (matches={}); skipping cleanly.", name, m.match_count);
            return false;
        }
        auto h = safetyhook::InlineHook::create(reinterpret_cast<void*>(m.address), detour);
        if (!h) {
            core::log_error("[Phase4B] SafetyHook failed on {} @ RVA {:#x}; skipping.", name, m.address - exe_base);
            return false;
        }
        slot = std::move(*h);
        core::log_info("[Phase4B] Hooked {} @ RVA {:#x}", name, m.address - exe_base);
        core::CrashGuard::instance().register_active_hook(std::string("Phase4B:") + name);
        return true;
    };

    if (cfg.enable_leaf_math_cache) {
        // Precompute 0-LSB bit-exact shared read-only LUT for SqrtInt(0..65535) using HOI4's own function BEFORE activating detour!
        const auto m_si = core::scan_main_text_unique(sigs::kFixedSqrtInt);
        if (m_si.is_unique()) {
            using SqrtIntFn = int64_t* (__fastcall*)(int64_t*, int32_t);
            const auto orig_sqrt_int = reinterpret_cast<SqrtIntFn>(m_si.address);
            g_sqrt_int_lut[0] = 0;
            for (uint32_t d2 = 1; d2 < kSqrtIntLutSize; ++d2) {
                int64_t tmp = 0;
                orig_sqrt_int(&tmp, static_cast<int32_t>(d2));
                g_sqrt_int_lut[d2] = tmp;
            }
            g_sqrt_int_lut_ready = true;
            core::log_info("[Phase4B] Precomputed exact RO SqrtInt LUT[0..{}] (512 KB shared, 0-LSB bit-exact; sqrt(100)={})",
                kSqrtIntLutSize - 1, g_sqrt_int_lut[100]);
            try_hook("CFixedPoint_SqrtInt", sigs::kFixedSqrtInt,
                reinterpret_cast<void*>(&detour_fixed_sqrt_int), g_hook_fixed_sqrt_int);
        } else {
            core::log_warn("[Phase4B] AOB mismatch for CFixedPoint_SqrtInt (matches={}); skipping cleanly.", m_si.match_count);
        }
    }

    if (cfg.enable_leaf_simd_accel) {
        // Resolve CModifierDef global pointer + layout automatically via Zydis BEFORE hooking CModifier::GetValue
        const auto m_mod = core::scan_main_text_unique(sigs::kModifierGetValue);
        if (m_mod.is_unique()) {
            const auto layout = core::OffsetResolver::extract_modifier_def_layout(
                reinterpret_cast<const uint8_t*>(m_mod.address), 0x120, m_mod.address);
            if (layout) {
                g_mod_layout = *layout;
                core::log_info(
                    "[OffsetResolver] CModifierDef layout auto-resolved: global_ptr_rva={:#x}, stride={:#x}, dlc=+{:#x}, flags=+{:#x}",
                    g_mod_layout.defs_global_ptr_addr - exe_base,
                    g_mod_layout.def_stride, g_mod_layout.dlc_mask_off, g_mod_layout.flags_off);
                try_hook("CModifier_GetValue", sigs::kModifierGetValue,
                    reinterpret_cast<void*>(&detour_modifier_getvalue), g_hook_modifier_getvalue);
            } else {
                core::log_warn("[OffsetResolver] Failed to resolve CModifierDef layout; skipping CModifier::GetValue cleanly.");
            }
        }

        try_hook("CVariableMap_Find", sigs::kVariableMapFind,
            reinterpret_cast<void*>(&detour_varmap_find), g_hook_varmap_find);
    }
}

void shutdown_phase4_leaf_hooks() {
    core::log_info(
        "[Phase4B] Stats: SqrtInt RO-LUT={} | ModifierGetValue dlc_fallback={} | VarMapFind hits~={} miss~={}",
        g_sqrt_int_lut_ready ? "active(65536)" : "off",
        g_mod_fallback.load(std::memory_order_relaxed),
        g_vmap_hits.load(std::memory_order_relaxed),
        g_vmap_misses.load(std::memory_order_relaxed));
}

} // namespace hoi4mt::hooks
