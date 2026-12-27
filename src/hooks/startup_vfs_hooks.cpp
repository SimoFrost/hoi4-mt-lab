#include "hooks/startup_vfs_hooks.hpp"
#include "core/crash_guard.hpp"
#include "core/logger.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cwctype>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace hoi4mt::hooks {

namespace {

using GetFileAttributesExWFn = BOOL(WINAPI*)(LPCWSTR, GET_FILEEX_INFO_LEVELS, LPVOID);
using FindFirstFileWFn       = HANDLE(WINAPI*)(LPCWSTR, LPWIN32_FIND_DATAW);

struct IatSlot {
    void** slot_addr = nullptr;
    void* original = nullptr;
};

IatSlot g_iat_get_attr{};
IatSlot g_iat_find_first{};

std::atomic<bool> g_vfs_active{ false };
std::atomic<bool> g_vfs_detached{ false };
std::atomic<uint32_t> g_vfs_in_flight{ 0 };

std::wstring g_game_dir_lower;
std::wstring g_workshop_marker = L"\\steamapps\\workshop\\content\\394360\\";

struct AttrCacheEntry {
    BOOL ok = FALSE;
    DWORD last_err = 0;
    WIN32_FILE_ATTRIBUTE_DATA data{};
};

constexpr size_t kNumShards = 64;

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)
#endif

struct alignas(64) AttrShard {
    SRWLOCK lock = SRWLOCK_INIT;
    std::unordered_map<std::wstring, AttrCacheEntry> map;
};

struct alignas(64) NegDirShard {
    SRWLOCK lock = SRWLOCK_INIT;
    std::unordered_set<std::wstring> missing_dirs;
};

#ifdef _MSC_VER
#pragma warning(pop)
#endif

std::array<AttrShard, kNumShards> g_attr_shards;
std::array<NegDirShard, kNumShards> g_neg_dir_shards;

alignas(64) std::atomic<uint64_t> g_stat_attr_hits{ 0 };
alignas(64) std::atomic<uint64_t> g_stat_attr_misses{ 0 };
alignas(64) std::atomic<uint64_t> g_stat_attr_bypass{ 0 };
alignas(64) std::atomic<uint64_t> g_stat_find_neg_hits{ 0 };
alignas(64) std::atomic<uint64_t> g_stat_find_calls{ 0 };
uint64_t g_attach_tick_ms = 0;

struct ScopedInFlight {
    ScopedInFlight() noexcept { g_vfs_in_flight.fetch_add(1, std::memory_order_acq_rel); }
    ~ScopedInFlight() noexcept { g_vfs_in_flight.fetch_sub(1, std::memory_order_release); }
};

inline uint64_t hash_wstring(std::wstring_view s) noexcept {
    uint64_t h = 14695981039346656037ULL;
    for (wchar_t c : s) {
        h ^= static_cast<uint64_t>(c);
        h *= 1099511628211ULL;
    }
    return h;
}

// Normalize path to lowercase with backslashes. Returns false if path is NOT inside
// a read-only game or Steam Workshop directory (so Documents/saves/logs are NEVER cached!).
bool normalize_readonly_path(LPCWSTR raw_path, std::wstring& out) {
    if (!raw_path || raw_path[0] == L'\0') return false;

    out.clear();
    out.reserve(128);
    bool prev_slash = false;
    for (const wchar_t* p = raw_path; *p; ++p) {
        wchar_t c = *p;
        if (c == L'/') c = L'\\';
        if (c == L'\\') {
            if (prev_slash && !out.empty()) continue;
            prev_slash = true;
        } else {
            prev_slash = false;
            c = static_cast<wchar_t>(std::towlower(c));
        }
        out.push_back(c);
    }

    // Relative paths inside HOI4 working directory (e.g. "common\...", "gfx\...", "interface\...")
    // are read-only game assets; exclude "hoi4mt_logs" or any absolute path outside game/workshop.
    if (out.size() >= 2 && out[1] == L':') {
        const bool in_game = (!g_game_dir_lower.empty() &&
            out.size() >= g_game_dir_lower.size() &&
            out.compare(0, g_game_dir_lower.size(), g_game_dir_lower) == 0);
        const bool in_workshop = (out.find(g_workshop_marker) != std::wstring::npos);
        if (!in_game && !in_workshop) {
            return false;
        }
        if (in_game && out.find(L"\\hoi4mt_logs") != std::wstring::npos) {
            return false;
        }
        return true;
    }

    // Relative path: ignore ".." escapes or hoi4mt_logs
    if (out.find(L"..") != std::wstring::npos || out.find(L"hoi4mt_logs") != std::wstring::npos) {
        return false;
    }
    return true;
}

BOOL WINAPI detour_get_file_attributes_ex_w(
    LPCWSTR lpFileName,
    GET_FILEEX_INFO_LEVELS fInfoLevelId,
    LPVOID lpFileInformation) {

    const auto orig = reinterpret_cast<GetFileAttributesExWFn>(g_iat_get_attr.original);
    if (!g_vfs_active.load(std::memory_order_acquire) ||
        fInfoLevelId != GetFileExInfoStandard ||
        !lpFileInformation || !lpFileName) {
        return orig(lpFileName, fInfoLevelId, lpFileInformation);
    }

    ScopedInFlight guard;
    if (!g_vfs_active.load(std::memory_order_acquire)) {
        return orig(lpFileName, fInfoLevelId, lpFileInformation);
    }

    thread_local std::wstring key;
    if (!normalize_readonly_path(lpFileName, key)) {
        g_stat_attr_bypass.fetch_add(1, std::memory_order_relaxed);
        return orig(lpFileName, fInfoLevelId, lpFileInformation);
    }

    const size_t shard_idx = static_cast<size_t>(hash_wstring(key)) & (kNumShards - 1);
    auto& shard = g_attr_shards[shard_idx];

    AcquireSRWLockShared(&shard.lock);
    auto it = shard.map.find(key);
    if (it != shard.map.end()) {
        const AttrCacheEntry entry = it->second;
        ReleaseSRWLockShared(&shard.lock);
        g_stat_attr_hits.fetch_add(1, std::memory_order_relaxed);
        if (entry.ok) {
            *static_cast<WIN32_FILE_ATTRIBUTE_DATA*>(lpFileInformation) = entry.data;
            return TRUE;
        }
        SetLastError(entry.last_err);
        return FALSE;
    }
    ReleaseSRWLockShared(&shard.lock);

    const BOOL ok = orig(lpFileName, fInfoLevelId, lpFileInformation);
    const DWORD err = ok ? 0 : GetLastError();
    g_stat_attr_misses.fetch_add(1, std::memory_order_relaxed);

    // Only cache successful lookups or clear missing-file/path errors (never transient sharing errors)
    if (ok || err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
        AttrCacheEntry entry{};
        entry.ok = ok;
        entry.last_err = err;
        if (ok) {
            entry.data = *static_cast<const WIN32_FILE_ATTRIBUTE_DATA*>(lpFileInformation);
        }
        AcquireSRWLockExclusive(&shard.lock);
        if (g_vfs_active.load(std::memory_order_relaxed) && shard.map.size() < 4096) {
            shard.map.try_emplace(key, entry);
        }
        ReleaseSRWLockExclusive(&shard.lock);
    }

    if (!ok) {
        SetLastError(err);
    }
    return ok;
}

HANDLE WINAPI detour_find_first_file_w(LPCWSTR lpFileName, LPWIN32_FIND_DATAW lpFindFileData) {
    const auto orig = reinterpret_cast<FindFirstFileWFn>(g_iat_find_first.original);
    if (!g_vfs_active.load(std::memory_order_acquire) || !lpFileName || !lpFindFileData) {
        return orig(lpFileName, lpFindFileData);
    }

    ScopedInFlight guard;
    if (!g_vfs_active.load(std::memory_order_acquire)) {
        return orig(lpFileName, lpFindFileData);
    }

    g_stat_find_calls.fetch_add(1, std::memory_order_relaxed);

    thread_local std::wstring norm;
    if (!normalize_readonly_path(lpFileName, norm)) {
        return orig(lpFileName, lpFindFileData);
    }

    // Extract parent directory before wildcard/filename
    const size_t slash = norm.find_last_of(L'\\');
    if (slash == std::wstring::npos || slash < 2) {
        return orig(lpFileName, lpFindFileData);
    }
    thread_local std::wstring parent_dir;
    parent_dir.assign(norm.data(), slash);

    const size_t shard_idx = static_cast<size_t>(hash_wstring(parent_dir)) & (kNumShards - 1);
    auto& shard = g_neg_dir_shards[shard_idx];

    AcquireSRWLockShared(&shard.lock);
    const bool known_missing = (shard.missing_dirs.find(parent_dir) != shard.missing_dirs.end());
    ReleaseSRWLockShared(&shard.lock);

    if (known_missing) {
        g_stat_find_neg_hits.fetch_add(1, std::memory_order_relaxed);
        SetLastError(ERROR_PATH_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }

    const HANDLE h = orig(lpFileName, lpFindFileData);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        if (err == ERROR_PATH_NOT_FOUND) {
            AcquireSRWLockExclusive(&shard.lock);
            if (g_vfs_active.load(std::memory_order_relaxed) && shard.missing_dirs.size() < 2048) {
                shard.missing_dirs.insert(parent_dir);
            }
            ReleaseSRWLockExclusive(&shard.lock);
        }
        SetLastError(err);
    }
    return h;
}

bool patch_main_exe_iat(const char* target_dll, const char* func_name, void* new_fn, IatSlot& out_slot) {
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (!base) return false;

    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;

    const auto& imp_dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (imp_dir.VirtualAddress == 0 || imp_dir.Size == 0) return false;

    const auto* desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + imp_dir.VirtualAddress);
    for (; desc->Name != 0; ++desc) {
        const char* dll = reinterpret_cast<const char*>(base + desc->Name);
        if (_stricmp(dll, target_dll) != 0) continue;

        const auto* orig_thunk = reinterpret_cast<const IMAGE_THUNK_DATA64*>(
            base + (desc->OriginalFirstThunk ? desc->OriginalFirstThunk : desc->FirstThunk));
        auto* iat_thunk = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + desc->FirstThunk);

        for (; orig_thunk->u1.AddressOfData != 0; ++orig_thunk, ++iat_thunk) {
            if (IMAGE_SNAP_BY_ORDINAL64(orig_thunk->u1.Ordinal)) continue;
            const auto* ibn = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + orig_thunk->u1.AddressOfData);
            if (std::strcmp(reinterpret_cast<const char*>(ibn->Name), func_name) == 0) {
                void** slot = reinterpret_cast<void**>(&iat_thunk->u1.Function);
                DWORD old_prot = 0;
                if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old_prot)) {
                    return false;
                }
                out_slot.slot_addr = slot;
                out_slot.original = *slot;
                *slot = new_fn;
                VirtualProtect(slot, sizeof(void*), old_prot, &old_prot);
                return true;
            }
        }
    }
    return false;
}

void restore_iat_slot(IatSlot& slot) noexcept {
    if (!slot.slot_addr || !slot.original) return;
    DWORD old_prot = 0;
    if (VirtualProtect(slot.slot_addr, sizeof(void*), PAGE_READWRITE, &old_prot)) {
        *slot.slot_addr = slot.original;
        VirtualProtect(slot.slot_addr, sizeof(void*), old_prot, &old_prot);
    }
    slot.slot_addr = nullptr;
}

} // namespace

void install_startup_vfs_hooks(const core::Phase4Config& cfg, const std::filesystem::path& game_dir) {
    if (!cfg.enable_startup_vfs_cache) {
        core::log_info("[StartupVFS] Disabled by config.");
        return;
    }

    g_game_dir_lower = game_dir.wstring();
    std::transform(g_game_dir_lower.begin(), g_game_dir_lower.end(), g_game_dir_lower.begin(),
        [](wchar_t c) { return (c == L'/') ? L'\\' : static_cast<wchar_t>(std::towlower(c)); });
    if (!g_game_dir_lower.empty() && g_game_dir_lower.back() != L'\\') {
        g_game_dir_lower.push_back(L'\\');
    }

    g_attach_tick_ms = GetTickCount64();
    g_vfs_detached.store(false, std::memory_order_relaxed);
    g_vfs_active.store(true, std::memory_order_release);

    const bool ok_attr = patch_main_exe_iat(
        "KERNEL32.dll", "GetFileAttributesExW",
        reinterpret_cast<void*>(&detour_get_file_attributes_ex_w), g_iat_get_attr);
    const bool ok_find = patch_main_exe_iat(
        "KERNEL32.dll", "FindFirstFileW",
        reinterpret_cast<void*>(&detour_find_first_file_w), g_iat_find_first);

    if (ok_attr || ok_find) {
        core::log_info(
            "[StartupVFS] Phase-0 Zero-Signature IAT cache active (GetFileAttributesExW={}, FindFirstFileW={}); "
            "will auto-detach & reclaim memory on 1st HourlyTick.",
            ok_attr, ok_find);
        core::CrashGuard::instance().register_active_hook("Phase4A:StartupVFS_IAT");
    } else {
        g_vfs_active.store(false, std::memory_order_release);
        core::log_warn("[StartupVFS] Could not locate KERNEL32 IAT entries; skipping cleanly.");
    }
}

void detach_startup_vfs_hooks() noexcept {
    if (g_vfs_detached.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    if (!g_vfs_active.exchange(false, std::memory_order_acq_rel)) {
        return;
    }

    // Restore original IAT slots immediately so zero future calls enter our detours
    restore_iat_slot(g_iat_get_attr);
    restore_iat_slot(g_iat_find_first);

    // Wait briefly for any in-flight startup probe to finish before freeing shard maps
    int spins = 0;
    while (g_vfs_in_flight.load(std::memory_order_acquire) > 0 && spins < 10000) {
        Sleep(0);
        ++spins;
    }

    size_t attr_entries = 0;
    size_t neg_dirs = 0;
    for (auto& s : g_attr_shards) {
        AcquireSRWLockExclusive(&s.lock);
        attr_entries += s.map.size();
        std::unordered_map<std::wstring, AttrCacheEntry>().swap(s.map);
        ReleaseSRWLockExclusive(&s.lock);
    }
    for (auto& s : g_neg_dir_shards) {
        AcquireSRWLockExclusive(&s.lock);
        neg_dirs += s.missing_dirs.size();
        std::unordered_set<std::wstring>().swap(s.missing_dirs);
        ReleaseSRWLockExclusive(&s.lock);
    }

    const uint64_t elapsed_ms = (g_attach_tick_ms > 0) ? (GetTickCount64() - g_attach_tick_ms) : 0;
    const uint64_t hits = g_stat_attr_hits.load(std::memory_order_relaxed);
    const uint64_t misses = g_stat_attr_misses.load(std::memory_order_relaxed);
    const double pct = (hits + misses) > 0 ? (100.0 * static_cast<double>(hits) / static_cast<double>(hits + misses)) : 0.0;

    core::log_info(
        "[StartupVFS] Auto-detached at +{:.2f}s & reclaimed {} attr / {} neg-dir entries | "
        "GetFileAttributesExW hits={} misses={} ({:.1f}% hit) bypass={} | FindFirstFileW calls={} neg_hits={}",
        static_cast<double>(elapsed_ms) / 1000.0,
        attr_entries, neg_dirs,
        hits, misses, pct,
        g_stat_attr_bypass.load(std::memory_order_relaxed),
        g_stat_find_calls.load(std::memory_order_relaxed),
        g_stat_find_neg_hits.load(std::memory_order_relaxed));
}

} // namespace hoi4mt::hooks
