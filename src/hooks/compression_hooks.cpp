#include "hooks/compression_hooks.hpp"
#include "hooks/signatures.hpp"
#include "core/aob_scanner.hpp"
#include "core/crash_guard.hpp"
#include "core/logger.hpp"

#include <safetyhook.hpp>
#include <windows.h>
#include <zlib-ng.h>

#include <atomic>
#include <cstdint>

namespace hoi4mt::hooks {

namespace {

// Exact Win64 x86_64 layout of hoi4.exe's statically linked zlib 1.2.8 z_stream (sizeof == 0x58).
// On Win64 LLP64, unsigned long (uLong) is 32 bits.
struct Hoi4ZStream {
    const uint8_t* next_in;   // +0x00
    uint32_t avail_in;        // +0x08
    uint32_t total_in;        // +0x0C
    uint8_t* next_out;        // +0x10
    uint32_t avail_out;       // +0x18
    uint32_t total_out;       // +0x1C
    const char* msg;          // +0x20
    void* state;              // +0x28
    void* zalloc;             // +0x30
    void* zfree;              // +0x38
    void* opaque;             // +0x40
    int32_t data_type;        // +0x48
    uint32_t adler;           // +0x4C
    uint32_t reserved;        // +0x50 (+4B padding -> 0x58)
};

static_assert(sizeof(Hoi4ZStream) == 0x58, "Hoi4ZStream must match zlib 1.2.8 Win64 size 0x58");
static_assert(offsetof(Hoi4ZStream, state) == 0x28);
static_assert(offsetof(Hoi4ZStream, adler) == 0x4C);

constexpr uint64_t kZngBridgeMagic = 0x484F49345A4E4731ULL; // "HOI4ZNG1"

struct ZngBridgeState {
    uint64_t magic = kZngBridgeMagic;
    const Hoi4ZStream* owner = nullptr;
    bool is_deflate = false;
    zng_stream zng{};
};

inline ZngBridgeState* try_get_bridge(Hoi4ZStream* strm, bool expect_deflate) noexcept {
    if (!strm || !strm->state) return nullptr;
    auto* bs = static_cast<ZngBridgeState*>(strm->state);
    if (bs->magic == kZngBridgeMagic && bs->owner == strm && bs->is_deflate == expect_deflate) {
        return bs;
    }
    return nullptr;
}

inline void sync_in(const Hoi4ZStream* src, zng_stream* dst) noexcept {
    dst->next_in = src->next_in;
    dst->avail_in = src->avail_in;
    dst->next_out = src->next_out;
    dst->avail_out = src->avail_out;
}

inline void sync_out(const zng_stream* src, Hoi4ZStream* dst) noexcept {
    dst->next_in = src->next_in;
    dst->avail_in = src->avail_in;
    dst->total_in = static_cast<uint32_t>(src->total_in);
    dst->next_out = src->next_out;
    dst->avail_out = src->avail_out;
    dst->total_out = static_cast<uint32_t>(src->total_out);
    dst->msg = src->msg;
    dst->data_type = src->data_type;
    dst->adler = src->adler;
}

SafetyHookInline g_hook_deflate_init2;
SafetyHookInline g_hook_deflate;
SafetyHookInline g_hook_deflate_reset;
SafetyHookInline g_hook_deflate_end;
SafetyHookInline g_hook_inflate_init2;
SafetyHookInline g_hook_inflate_init;
SafetyHookInline g_hook_inflate;
SafetyHookInline g_hook_inflate_reset;
SafetyHookInline g_hook_inflate_end;

alignas(64) std::atomic<uint64_t> g_stat_deflate_streams{ 0 };
alignas(64) std::atomic<uint64_t> g_stat_inflate_streams{ 0 };
alignas(64) std::atomic<uint64_t> g_stat_deflate_bytes_in{ 0 };
alignas(64) std::atomic<uint64_t> g_stat_inflate_bytes_out{ 0 };

int __cdecl detour_deflate_init2(
    Hoi4ZStream* strm, int level, int method, int window_bits,
    int mem_level, int strategy, const char* version, int stream_size) {

    if (!strm || !version || version[0] != '1' || stream_size != static_cast<int>(sizeof(Hoi4ZStream))) {
        return g_hook_deflate_init2.unsafe_call<int>(strm, level, method, window_bits, mem_level, strategy, version, stream_size);
    }

    auto* bs = new (std::nothrow) ZngBridgeState{};
    if (!bs) return Z_MEM_ERROR;
    bs->owner = strm;
    bs->is_deflate = true;

    const int rc = zng_deflateInit2(&bs->zng, level, method, window_bits, mem_level, strategy);
    if (rc != Z_OK) {
        strm->msg = bs->zng.msg;
        strm->state = nullptr;
        bs->magic = 0;
        delete bs;
        return rc;
    }

    strm->state = bs;
    strm->total_in = 0;
    strm->total_out = 0;
    strm->msg = nullptr;
    strm->data_type = bs->zng.data_type;
    strm->adler = bs->zng.adler;
    g_stat_deflate_streams.fetch_add(1, std::memory_order_relaxed);
    return Z_OK;
}

int __cdecl detour_deflate(Hoi4ZStream* strm, int flush) {
    if (auto* bs = try_get_bridge(strm, true)) {
        const uint32_t in_before = strm->avail_in;
        sync_in(strm, &bs->zng);
        const int rc = zng_deflate(&bs->zng, flush);
        sync_out(&bs->zng, strm);
        if (in_before >= strm->avail_in) {
            g_stat_deflate_bytes_in.fetch_add(in_before - strm->avail_in, std::memory_order_relaxed);
        }
        return rc;
    }
    return g_hook_deflate.unsafe_call<int>(strm, flush);
}

int __cdecl detour_deflate_reset(Hoi4ZStream* strm) {
    if (auto* bs = try_get_bridge(strm, true)) {
        const int rc = zng_deflateReset(&bs->zng);
        sync_out(&bs->zng, strm);
        return rc;
    }
    return g_hook_deflate_reset.unsafe_call<int>(strm);
}

int __cdecl detour_deflate_end(Hoi4ZStream* strm) {
    if (auto* bs = try_get_bridge(strm, true)) {
        const int rc = zng_deflateEnd(&bs->zng);
        strm->state = nullptr;
        strm->msg = bs->zng.msg;
        bs->magic = 0;
        delete bs;
        return rc;
    }
    return g_hook_deflate_end.unsafe_call<int>(strm);
}

int __cdecl detour_inflate_init2(Hoi4ZStream* strm, int window_bits, const char* version, int stream_size) {
    if (!strm || !version || version[0] != '1' || stream_size != static_cast<int>(sizeof(Hoi4ZStream))) {
        return g_hook_inflate_init2.unsafe_call<int>(strm, window_bits, version, stream_size);
    }

    auto* bs = new (std::nothrow) ZngBridgeState{};
    if (!bs) return Z_MEM_ERROR;
    bs->owner = strm;
    bs->is_deflate = false;
    bs->zng.next_in = strm->next_in;
    bs->zng.avail_in = strm->avail_in;

    const int rc = zng_inflateInit2(&bs->zng, window_bits);
    if (rc != Z_OK) {
        strm->msg = bs->zng.msg;
        strm->state = nullptr;
        bs->magic = 0;
        delete bs;
        return rc;
    }

    strm->state = bs;
    strm->total_in = 0;
    strm->total_out = 0;
    strm->msg = nullptr;
    strm->data_type = bs->zng.data_type;
    strm->adler = bs->zng.adler;
    g_stat_inflate_streams.fetch_add(1, std::memory_order_relaxed);
    return Z_OK;
}

int __cdecl detour_inflate_init(Hoi4ZStream* strm, const char* version, int stream_size) {
    return detour_inflate_init2(strm, MAX_WBITS, version, stream_size);
}

int __cdecl detour_inflate(Hoi4ZStream* strm, int flush) {
    if (auto* bs = try_get_bridge(strm, false)) {
        const uint32_t out_before = strm->avail_out;
        sync_in(strm, &bs->zng);
        const int rc = zng_inflate(&bs->zng, flush);
        sync_out(&bs->zng, strm);
        if (out_before >= strm->avail_out) {
            g_stat_inflate_bytes_out.fetch_add(out_before - strm->avail_out, std::memory_order_relaxed);
        }
        return rc;
    }
    return g_hook_inflate.unsafe_call<int>(strm, flush);
}

int __cdecl detour_inflate_reset(Hoi4ZStream* strm) {
    if (auto* bs = try_get_bridge(strm, false)) {
        const int rc = zng_inflateReset(&bs->zng);
        sync_out(&bs->zng, strm);
        return rc;
    }
    return g_hook_inflate_reset.unsafe_call<int>(strm);
}

int __cdecl detour_inflate_end(Hoi4ZStream* strm) {
    if (auto* bs = try_get_bridge(strm, false)) {
        const int rc = zng_inflateEnd(&bs->zng);
        strm->state = nullptr;
        strm->msg = bs->zng.msg;
        bs->magic = 0;
        delete bs;
        return rc;
    }
    return g_hook_inflate_end.unsafe_call<int>(strm);
}

} // namespace

void install_compression_hooks(const core::Phase4Config& cfg) {
    if (!cfg.enable_zlib_ng_bridge) {
        core::log_info("[Compression] zlib-ng bridge disabled by config.");
        return;
    }

    const auto exe_base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));

    // Atomic scan: Deflate family (4-of-4) and Inflate family (5-of-5) must each match cleanly
    const auto r_dinit2 = core::scan_main_text_unique(sigs::kZlibDeflateInit2);
    const auto r_def    = core::scan_main_text_unique(sigs::kZlibDeflate);
    const auto r_dreset = core::scan_main_text_unique(sigs::kZlibDeflateReset);
    const auto r_dend   = core::scan_main_text_unique(sigs::kZlibDeflateEnd);

    const auto r_iinit2 = core::scan_main_text_unique(sigs::kZlibInflateInit2);
    const auto r_iinit  = core::scan_main_text_unique(sigs::kZlibInflateInit);
    const auto r_inf    = core::scan_main_text_unique(sigs::kZlibInflate);
    const auto r_ireset = core::scan_main_text_unique(sigs::kZlibInflateReset);
    const auto r_iend   = core::scan_main_text_unique(sigs::kZlibInflateEnd);

    if (r_dinit2.is_unique() && r_def.is_unique() && r_dreset.is_unique() && r_dend.is_unique()) {
        // Hook consumers (deflate/reset/end) BEFORE producer (deflateInit2_)
        auto h_def    = safetyhook::InlineHook::create(reinterpret_cast<void*>(r_def.address), reinterpret_cast<void*>(&detour_deflate));
        auto h_dreset = safetyhook::InlineHook::create(reinterpret_cast<void*>(r_dreset.address), reinterpret_cast<void*>(&detour_deflate_reset));
        auto h_dend   = safetyhook::InlineHook::create(reinterpret_cast<void*>(r_dend.address), reinterpret_cast<void*>(&detour_deflate_end));
        auto h_dinit2 = safetyhook::InlineHook::create(reinterpret_cast<void*>(r_dinit2.address), reinterpret_cast<void*>(&detour_deflate_init2));
        if (h_def && h_dreset && h_dend && h_dinit2) {
            g_hook_deflate       = std::move(*h_def);
            g_hook_deflate_reset = std::move(*h_dreset);
            g_hook_deflate_end   = std::move(*h_dend);
            g_hook_deflate_init2 = std::move(*h_dinit2);
            core::log_info(
                "[Compression] zlib-ng {} Deflate bridge active! (init2={:#x}, def={:#x}, reset={:#x}, end={:#x})",
                zlibng_version(),
                r_dinit2.address - exe_base, r_def.address - exe_base,
                r_dreset.address - exe_base, r_dend.address - exe_base);
            core::CrashGuard::instance().register_active_hook("Phase4A:zlib_ng_deflate");
        }
    } else {
        core::log_warn("[Compression] Deflate AOB mismatch; skipping Deflate bridge cleanly.");
    }

    if (r_iinit2.is_unique() && r_iinit.is_unique() && r_inf.is_unique() && r_ireset.is_unique() && r_iend.is_unique()) {
        auto h_inf    = safetyhook::InlineHook::create(reinterpret_cast<void*>(r_inf.address), reinterpret_cast<void*>(&detour_inflate));
        auto h_ireset = safetyhook::InlineHook::create(reinterpret_cast<void*>(r_ireset.address), reinterpret_cast<void*>(&detour_inflate_reset));
        auto h_iend   = safetyhook::InlineHook::create(reinterpret_cast<void*>(r_iend.address), reinterpret_cast<void*>(&detour_inflate_end));
        auto h_iinit2 = safetyhook::InlineHook::create(reinterpret_cast<void*>(r_iinit2.address), reinterpret_cast<void*>(&detour_inflate_init2));
        auto h_iinit  = safetyhook::InlineHook::create(reinterpret_cast<void*>(r_iinit.address), reinterpret_cast<void*>(&detour_inflate_init));
        if (h_inf && h_ireset && h_iend && h_iinit2 && h_iinit) {
            g_hook_inflate       = std::move(*h_inf);
            g_hook_inflate_reset = std::move(*h_ireset);
            g_hook_inflate_end   = std::move(*h_iend);
            g_hook_inflate_init2 = std::move(*h_iinit2);
            g_hook_inflate_init  = std::move(*h_iinit);
            core::log_info(
                "[Compression] zlib-ng {} Inflate bridge active! (init2={:#x}, init={:#x}, inf={:#x}, reset={:#x}, end={:#x})",
                zlibng_version(),
                r_iinit2.address - exe_base, r_iinit.address - exe_base, r_inf.address - exe_base,
                r_ireset.address - exe_base, r_iend.address - exe_base);
            core::CrashGuard::instance().register_active_hook("Phase4A:zlib_ng_inflate");
        }
    } else {
        core::log_warn("[Compression] Inflate AOB mismatch; skipping Inflate bridge cleanly.");
    }
}

void shutdown_compression_hooks() {
    const double def_mb = static_cast<double>(g_stat_deflate_bytes_in.load(std::memory_order_relaxed)) / (1024.0 * 1024.0);
    const double inf_mb = static_cast<double>(g_stat_inflate_bytes_out.load(std::memory_order_relaxed)) / (1024.0 * 1024.0);
    core::log_info(
        "[Compression] zlib-ng stats: deflate_streams={} ({:.2f} MB in) | inflate_streams={} ({:.2f} MB out)",
        g_stat_deflate_streams.load(std::memory_order_relaxed), def_mb,
        g_stat_inflate_streams.load(std::memory_order_relaxed), inf_mb);
}

} // namespace hoi4mt::hooks
