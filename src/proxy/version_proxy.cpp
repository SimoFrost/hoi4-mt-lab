#include "proxy/version_proxy.hpp"

#include <windows.h>
#include <atomic>

namespace {

using FnGetFileVersionInfoA = BOOL(WINAPI*)(LPCSTR, DWORD, DWORD, LPVOID);
using FnGetFileVersionInfoByHandle = int(WINAPI*)(int, LPCWSTR, int, int);
using FnGetFileVersionInfoExA = BOOL(WINAPI*)(DWORD, LPCSTR, DWORD, DWORD, LPVOID);
using FnGetFileVersionInfoExW = BOOL(WINAPI*)(DWORD, LPCWSTR, DWORD, DWORD, LPVOID);
using FnGetFileVersionInfoSizeA = DWORD(WINAPI*)(LPCSTR, LPDWORD);
using FnGetFileVersionInfoSizeExA = DWORD(WINAPI*)(DWORD, LPCSTR, LPDWORD);
using FnGetFileVersionInfoSizeExW = DWORD(WINAPI*)(DWORD, LPCWSTR, LPDWORD);
using FnGetFileVersionInfoSizeW = DWORD(WINAPI*)(LPCWSTR, LPDWORD);
using FnGetFileVersionInfoW = BOOL(WINAPI*)(LPCWSTR, DWORD, DWORD, LPVOID);
using FnVerFindFileA = DWORD(WINAPI*)(DWORD, LPCSTR, LPCSTR, LPCSTR, LPSTR, PUINT, LPSTR, PUINT);
using FnVerFindFileW = DWORD(WINAPI*)(DWORD, LPCWSTR, LPCWSTR, LPCWSTR, LPWSTR, PUINT, LPWSTR, PUINT);
using FnVerInstallFileA = DWORD(WINAPI*)(DWORD, LPCSTR, LPCSTR, LPCSTR, LPCSTR, LPCSTR, LPSTR, PUINT);
using FnVerInstallFileW = DWORD(WINAPI*)(DWORD, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, LPWSTR, PUINT);
using FnVerLanguageNameA = DWORD(WINAPI*)(DWORD, LPSTR, DWORD);
using FnVerLanguageNameW = DWORD(WINAPI*)(DWORD, LPWSTR, DWORD);
using FnVerQueryValueA = BOOL(WINAPI*)(LPCVOID, LPCSTR, LPVOID*, PUINT);
using FnVerQueryValueW = BOOL(WINAPI*)(LPCVOID, LPCWSTR, LPVOID*, PUINT);

struct SystemVersionExports {
    HMODULE module = nullptr;
    FnGetFileVersionInfoA pGetFileVersionInfoA = nullptr;
    FnGetFileVersionInfoByHandle pGetFileVersionInfoByHandle = nullptr;
    FnGetFileVersionInfoExA pGetFileVersionInfoExA = nullptr;
    FnGetFileVersionInfoExW pGetFileVersionInfoExW = nullptr;
    FnGetFileVersionInfoSizeA pGetFileVersionInfoSizeA = nullptr;
    FnGetFileVersionInfoSizeExA pGetFileVersionInfoSizeExA = nullptr;
    FnGetFileVersionInfoSizeExW pGetFileVersionInfoSizeExW = nullptr;
    FnGetFileVersionInfoSizeW pGetFileVersionInfoSizeW = nullptr;
    FnGetFileVersionInfoW pGetFileVersionInfoW = nullptr;
    FnVerFindFileA pVerFindFileA = nullptr;
    FnVerFindFileW pVerFindFileW = nullptr;
    FnVerInstallFileA pVerInstallFileA = nullptr;
    FnVerInstallFileW pVerInstallFileW = nullptr;
    FnVerLanguageNameA pVerLanguageNameA = nullptr;
    FnVerLanguageNameW pVerLanguageNameW = nullptr;
    FnVerQueryValueA pVerQueryValueA = nullptr;
    FnVerQueryValueW pVerQueryValueW = nullptr;
};

SystemVersionExports g_sys{};
INIT_ONCE g_init_once = INIT_ONCE_STATIC_INIT;

BOOL CALLBACK InitSystemVersionCallback(PINIT_ONCE, PVOID, PVOID*) {
    wchar_t sys_dir[MAX_PATH]{};
    const UINT len = GetSystemDirectoryW(sys_dir, MAX_PATH);
    if (len == 0 || len >= MAX_PATH - 16) {
        return FALSE;
    }

    wchar_t dll_path[MAX_PATH]{};
    lstrcpynW(dll_path, sys_dir, MAX_PATH);
    lstrcatW(dll_path, L"\\version.dll");

    HMODULE mod = LoadLibraryExW(dll_path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!mod) {
        return FALSE;
    }

    g_sys.module = mod;
    g_sys.pGetFileVersionInfoA = reinterpret_cast<FnGetFileVersionInfoA>(GetProcAddress(mod, "GetFileVersionInfoA"));
    g_sys.pGetFileVersionInfoByHandle = reinterpret_cast<FnGetFileVersionInfoByHandle>(GetProcAddress(mod, "GetFileVersionInfoByHandle"));
    g_sys.pGetFileVersionInfoExA = reinterpret_cast<FnGetFileVersionInfoExA>(GetProcAddress(mod, "GetFileVersionInfoExA"));
    g_sys.pGetFileVersionInfoExW = reinterpret_cast<FnGetFileVersionInfoExW>(GetProcAddress(mod, "GetFileVersionInfoExW"));
    g_sys.pGetFileVersionInfoSizeA = reinterpret_cast<FnGetFileVersionInfoSizeA>(GetProcAddress(mod, "GetFileVersionInfoSizeA"));
    g_sys.pGetFileVersionInfoSizeExA = reinterpret_cast<FnGetFileVersionInfoSizeExA>(GetProcAddress(mod, "GetFileVersionInfoSizeExA"));
    g_sys.pGetFileVersionInfoSizeExW = reinterpret_cast<FnGetFileVersionInfoSizeExW>(GetProcAddress(mod, "GetFileVersionInfoSizeExW"));
    g_sys.pGetFileVersionInfoSizeW = reinterpret_cast<FnGetFileVersionInfoSizeW>(GetProcAddress(mod, "GetFileVersionInfoSizeW"));
    g_sys.pGetFileVersionInfoW = reinterpret_cast<FnGetFileVersionInfoW>(GetProcAddress(mod, "GetFileVersionInfoW"));
    g_sys.pVerFindFileA = reinterpret_cast<FnVerFindFileA>(GetProcAddress(mod, "VerFindFileA"));
    g_sys.pVerFindFileW = reinterpret_cast<FnVerFindFileW>(GetProcAddress(mod, "VerFindFileW"));
    g_sys.pVerInstallFileA = reinterpret_cast<FnVerInstallFileA>(GetProcAddress(mod, "VerInstallFileA"));
    g_sys.pVerInstallFileW = reinterpret_cast<FnVerInstallFileW>(GetProcAddress(mod, "VerInstallFileW"));
    g_sys.pVerLanguageNameA = reinterpret_cast<FnVerLanguageNameA>(GetProcAddress(mod, "VerLanguageNameA"));
    g_sys.pVerLanguageNameW = reinterpret_cast<FnVerLanguageNameW>(GetProcAddress(mod, "VerLanguageNameW"));
    g_sys.pVerQueryValueA = reinterpret_cast<FnVerQueryValueA>(GetProcAddress(mod, "VerQueryValueA"));
    g_sys.pVerQueryValueW = reinterpret_cast<FnVerQueryValueW>(GetProcAddress(mod, "VerQueryValueW"));
    return TRUE;
}

} // namespace

namespace hoi4mt::proxy {

bool ensure_system_version_loaded() noexcept {
    return InitOnceExecuteOnce(&g_init_once, InitSystemVersionCallback, nullptr, nullptr) != FALSE;
}

void unload_system_version() noexcept {
    if (g_sys.module) {
        FreeLibrary(g_sys.module);
        g_sys.module = nullptr;
    }
}

} // namespace hoi4mt::proxy

extern "C" {

BOOL WINAPI Proxy_GetFileVersionInfoA(LPCSTR a, DWORD b, DWORD c, LPVOID d) {
    if (!hoi4mt::proxy::ensure_system_version_loaded() || !g_sys.pGetFileVersionInfoA) return FALSE;
    return g_sys.pGetFileVersionInfoA(a, b, c, d);
}

int WINAPI Proxy_GetFileVersionInfoByHandle(int a, LPCWSTR b, int c, int d) {
    if (!hoi4mt::proxy::ensure_system_version_loaded() || !g_sys.pGetFileVersionInfoByHandle) return 0;
    return g_sys.pGetFileVersionInfoByHandle(a, b, c, d);
}

BOOL WINAPI Proxy_GetFileVersionInfoExA(DWORD a, LPCSTR b, DWORD c, DWORD d, LPVOID e) {
    if (!hoi4mt::proxy::ensure_system_version_loaded() || !g_sys.pGetFileVersionInfoExA) return FALSE;
    return g_sys.pGetFileVersionInfoExA(a, b, c, d, e);
}

BOOL WINAPI Proxy_GetFileVersionInfoExW(DWORD a, LPCWSTR b, DWORD c, DWORD d, LPVOID e) {
    if (!hoi4mt::proxy::ensure_system_version_loaded() || !g_sys.pGetFileVersionInfoExW) return FALSE;
    return g_sys.pGetFileVersionInfoExW(a, b, c, d, e);
}

DWORD WINAPI Proxy_GetFileVersionInfoSizeA(LPCSTR a, LPDWORD b) {
    if (!hoi4mt::proxy::ensure_system_version_loaded() || !g_sys.pGetFileVersionInfoSizeA) return 0;
    return g_sys.pGetFileVersionInfoSizeA(a, b);
}

DWORD WINAPI Proxy_GetFileVersionInfoSizeExA(DWORD a, LPCSTR b, LPDWORD c) {
    if (!hoi4mt::proxy::ensure_system_version_loaded() || !g_sys.pGetFileVersionInfoSizeExA) return 0;
    return g_sys.pGetFileVersionInfoSizeExA(a, b, c);
}

DWORD WINAPI Proxy_GetFileVersionInfoSizeExW(DWORD a, LPCWSTR b, LPDWORD c) {
    if (!hoi4mt::proxy::ensure_system_version_loaded() || !g_sys.pGetFileVersionInfoSizeExW) return 0;
    return g_sys.pGetFileVersionInfoSizeExW(a, b, c);
}

DWORD WINAPI Proxy_GetFileVersionInfoSizeW(LPCWSTR a, LPDWORD b) {
    if (!hoi4mt::proxy::ensure_system_version_loaded() || !g_sys.pGetFileVersionInfoSizeW) return 0;
    return g_sys.pGetFileVersionInfoSizeW(a, b);
}

BOOL WINAPI Proxy_GetFileVersionInfoW(LPCWSTR a, DWORD b, DWORD c, LPVOID d) {
    if (!hoi4mt::proxy::ensure_system_version_loaded() || !g_sys.pGetFileVersionInfoW) return FALSE;
    return g_sys.pGetFileVersionInfoW(a, b, c, d);
}

DWORD WINAPI Proxy_VerFindFileA(DWORD a, LPCSTR b, LPCSTR c, LPCSTR d, LPSTR e, PUINT f, LPSTR g, PUINT h) {
    if (!hoi4mt::proxy::ensure_system_version_loaded() || !g_sys.pVerFindFileA) return 0;
    return g_sys.pVerFindFileA(a, b, c, d, e, f, g, h);
}

DWORD WINAPI Proxy_VerFindFileW(DWORD a, LPCWSTR b, LPCWSTR c, LPCWSTR d, LPWSTR e, PUINT f, LPWSTR g, PUINT h) {
    if (!hoi4mt::proxy::ensure_system_version_loaded() || !g_sys.pVerFindFileW) return 0;
    return g_sys.pVerFindFileW(a, b, c, d, e, f, g, h);
}

DWORD WINAPI Proxy_VerInstallFileA(DWORD a, LPCSTR b, LPCSTR c, LPCSTR d, LPCSTR e, LPCSTR f, LPSTR g, PUINT h) {
    if (!hoi4mt::proxy::ensure_system_version_loaded() || !g_sys.pVerInstallFileA) return 0;
    return g_sys.pVerInstallFileA(a, b, c, d, e, f, g, h);
}

DWORD WINAPI Proxy_VerInstallFileW(DWORD a, LPCWSTR b, LPCWSTR c, LPCWSTR d, LPCWSTR e, LPCWSTR f, LPWSTR g, PUINT h) {
    if (!hoi4mt::proxy::ensure_system_version_loaded() || !g_sys.pVerInstallFileW) return 0;
    return g_sys.pVerInstallFileW(a, b, c, d, e, f, g, h);
}

DWORD WINAPI Proxy_VerLanguageNameA(DWORD a, LPSTR b, DWORD c) {
    if (!hoi4mt::proxy::ensure_system_version_loaded() || !g_sys.pVerLanguageNameA) return 0;
    return g_sys.pVerLanguageNameA(a, b, c);
}

DWORD WINAPI Proxy_VerLanguageNameW(DWORD a, LPWSTR b, DWORD c) {
    if (!hoi4mt::proxy::ensure_system_version_loaded() || !g_sys.pVerLanguageNameW) return 0;
    return g_sys.pVerLanguageNameW(a, b, c);
}

BOOL WINAPI Proxy_VerQueryValueA(LPCVOID a, LPCSTR b, LPVOID* c, PUINT d) {
    if (!hoi4mt::proxy::ensure_system_version_loaded() || !g_sys.pVerQueryValueA) return FALSE;
    return g_sys.pVerQueryValueA(a, b, c, d);
}

BOOL WINAPI Proxy_VerQueryValueW(LPCVOID a, LPCWSTR b, LPVOID* c, PUINT d) {
    if (!hoi4mt::proxy::ensure_system_version_loaded() || !g_sys.pVerQueryValueW) return FALSE;
    return g_sys.pVerQueryValueW(a, b, c, d);
}

} // extern "C"
