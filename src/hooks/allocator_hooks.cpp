#include "hooks/allocator_hooks.hpp"
#include "hooks/signatures.hpp"
#include "core/aob_scanner.hpp"
#include "core/conflict_guard.hpp"
#include "core/crash_guard.hpp"
#include "core/logger.hpp"

#include <mimalloc.h>
#include <safetyhook.hpp>
#include <windows.h>

#include <algorithm>
#include <cstring>

namespace hoi4mt::hooks {

namespace {

SafetyHookInline g_hook_free;
SafetyHookInline g_hook_malloc;
SafetyHookInline g_hook_calloc;
SafetyHookInline g_hook_realloc;
SafetyHookInline g_hook_msize;

constexpr size_t kMaxCrtAlloc = static_cast<size_t>(-0x20);

void __cdecl detour_free_base(void* ptr) {
    if (!ptr) return;
    if (mi_is_in_heap_region(ptr)) {
        mi_free(ptr);
        return;
    }
    g_hook_free.unsafe_call<void>(ptr);
}

void* __cdecl detour_malloc_base(size_t size) {
    if (size > kMaxCrtAlloc) {
        return nullptr;
    }
    return mi_malloc(size ? size : 1);
}

void* __cdecl detour_calloc_base(size_t count, size_t size) {
    if (count != 0 && size > (kMaxCrtAlloc / count)) {
        return nullptr;
    }
    const size_t n = count ? count : 1;
    const size_t s = size ? size : 1;
    return mi_calloc(n, s);
}

size_t __cdecl detour_msize_base(void* ptr) {
    if (!ptr) {
        return g_hook_msize.unsafe_call<size_t>(ptr);
    }
    if (mi_is_in_heap_region(ptr)) {
        return mi_usable_size(ptr);
    }
    return g_hook_msize.unsafe_call<size_t>(ptr);
}

void* __cdecl detour_realloc_base(void* ptr, size_t new_size) {
    if (!ptr) {
        return detour_malloc_base(new_size);
    }
    if (new_size == 0) {
        detour_free_base(ptr);
        return nullptr;
    }
    if (new_size > kMaxCrtAlloc) {
        return nullptr;
    }
    if (mi_is_in_heap_region(ptr)) {
        return mi_realloc(ptr, new_size);
    }

    // Pointer originated from Windows CRT heap prior to hook activation:
    // safely migrate to mimalloc and release old block via original _free_base.
    const size_t old_size = g_hook_msize.unsafe_call<size_t>(ptr);
    void* fresh = mi_malloc(new_size);
    if (!fresh) {
        return nullptr;
    }
    if (old_size != static_cast<size_t>(-1) && old_size > 0) {
        std::memcpy(fresh, ptr, std::min(old_size, new_size));
    }
    g_hook_free.unsafe_call<void>(ptr);
    return fresh;
}

} // namespace

bool install_allocator_hooks(const core::AllocatorConfig& cfg) {
    if (!cfg.enable_mimalloc) {
        core::log_info("[Allocator] mimalloc override disabled by config.");
        return false;
    }

    const auto exe_base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));

    const auto r_free = core::scan_main_text_unique(sigs::kFreeBase);
    const auto r_malloc = core::scan_main_text_unique(sigs::kMallocBase);
    const auto r_calloc = core::scan_main_text_unique(sigs::kCallocBase);
    const auto r_realloc = core::scan_main_text_unique(sigs::kReallocBase);
    const auto r_msize = core::scan_main_text_unique(sigs::kMsizeBase);

    if (!r_free.is_unique() || !r_malloc.is_unique() || !r_calloc.is_unique() ||
        !r_realloc.is_unique() || !r_msize.is_unique()) {
        core::log_warn(
            "[Allocator] Atomic 5-of-5 AOB scan failed (free={}, malloc={}, calloc={}, realloc={}, msize={}). "
            "Skipping mimalloc override cleanly to keep CRT heap consistent.",
            r_free.match_count, r_malloc.match_count, r_calloc.match_count,
            r_realloc.match_count, r_msize.match_count);
        return false;
    }

    if (core::is_prologue_already_hooked(reinterpret_cast<const void*>(r_malloc.address)) ||
        core::is_prologue_already_hooked(reinterpret_cast<const void*>(r_free.address))) {
        core::log_warn("[Allocator] CRT malloc/free already hooked by another module; skipping mimalloc takeover to avoid heap conflict.");
        return false;
    }

    // Warm up mimalloc on the current thread before redirecting hoi4.exe allocations.
    if (cfg.lazy_commit) mi_option_set(mi_option_eager_commit, 0);
    mi_process_init();
    core::log_info("[Lab4.2] eager_commit={} purge_delay_ms={}",mi_option_get(mi_option_eager_commit),mi_option_get(mi_option_purge_delay));
    mi_thread_init();

    // Create all hooks disabled first so we can verify zero trampoline failures before activating any.
    auto h_free = safetyhook::InlineHook::create(
        reinterpret_cast<void*>(r_free.address), reinterpret_cast<void*>(&detour_free_base),
        safetyhook::InlineHook::StartDisabled);
    auto h_msize = safetyhook::InlineHook::create(
        reinterpret_cast<void*>(r_msize.address), reinterpret_cast<void*>(&detour_msize_base),
        safetyhook::InlineHook::StartDisabled);
    auto h_realloc = safetyhook::InlineHook::create(
        reinterpret_cast<void*>(r_realloc.address), reinterpret_cast<void*>(&detour_realloc_base),
        safetyhook::InlineHook::StartDisabled);
    auto h_malloc = safetyhook::InlineHook::create(
        reinterpret_cast<void*>(r_malloc.address), reinterpret_cast<void*>(&detour_malloc_base),
        safetyhook::InlineHook::StartDisabled);
    auto h_calloc = safetyhook::InlineHook::create(
        reinterpret_cast<void*>(r_calloc.address), reinterpret_cast<void*>(&detour_calloc_base),
        safetyhook::InlineHook::StartDisabled);

    if (!h_free || !h_msize || !h_realloc || !h_malloc || !h_calloc) {
        core::log_error("[Allocator] SafetyHook trampoline creation failed for one or more CRT functions; aborting mimalloc override.");
        return false;
    }

    g_hook_free = std::move(*h_free);
    g_hook_msize = std::move(*h_msize);
    g_hook_realloc = std::move(*h_realloc);
    g_hook_malloc = std::move(*h_malloc);
    g_hook_calloc = std::move(*h_calloc);

    // Enable consumers (free/msize/realloc) BEFORE producers (malloc/calloc)!
    auto e1 = g_hook_free.enable();
    auto e2 = g_hook_msize.enable();
    auto e3 = g_hook_realloc.enable();
    auto e4 = g_hook_malloc.enable();
    auto e5 = g_hook_calloc.enable();

    if (!e1 || !e2 || !e3 || !e4 || !e5) {
        core::log_error("[Allocator] Failed to enable all 5 mimalloc hooks cleanly.");
        return false;
    }

    core::log_info(
        "[Allocator] mimalloc v{} active! Hooked CRT RVAs: free={:#x}, malloc={:#x}, calloc={:#x}, realloc={:#x}, msize={:#x}",
        mi_version(),
        r_free.address - exe_base,
        r_malloc.address - exe_base,
        r_calloc.address - exe_base,
        r_realloc.address - exe_base,
        r_msize.address - exe_base);

    core::CrashGuard::instance().register_active_hook("Allocator:mimalloc_5x_CRT");
    return true;
}

} // namespace hoi4mt::hooks
