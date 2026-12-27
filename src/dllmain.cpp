#include "hooks/hook_manager.hpp"
#include "proxy/version_proxy.hpp"

#include <windows.h>
#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <string>

namespace {

bool g_is_hoi4_process = false;

bool check_is_hoi4_exe(std::filesystem::path& out_dir) {
    wchar_t path_buf[MAX_PATH * 2]{};
    const DWORD len = GetModuleFileNameW(nullptr, path_buf, static_cast<DWORD>(std::size(path_buf)));
    if (len == 0) return false;

    std::filesystem::path exe_path(path_buf);
    out_dir = exe_path.parent_path();

    std::wstring fname = exe_path.filename().wstring();
    std::transform(fname.begin(), fname.end(), fname.begin(),
        [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return fname == L"hoi4.exe";
}

} // namespace

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved) {
    switch (reason) {
        case DLL_PROCESS_ATTACH: {
            DisableThreadLibraryCalls(hinst);
            std::filesystem::path game_dir;
            if (check_is_hoi4_exe(game_dir)) {
                g_is_hoi4_process = true;
                // NOTE: We intentionally initialize inside DLL_PROCESS_ATTACH (without calling LoadLibrary
                // on external DLLs) so mimalloc & GetCoreCount hooks are active BEFORE hoi4.exe's CRT
                // startup and TaskSystem initialization run!
                hoi4mt::hooks::initialize_plugin(game_dir);
            }
            break;
        }
        case DLL_PROCESS_DETACH: {
            if (g_is_hoi4_process) {
                hoi4mt::hooks::shutdown_plugin();
            }
            if (reserved == nullptr) {
                hoi4mt::proxy::unload_system_version();
            }
            break;
        }
        default:
            break;
    }
    return TRUE;
}
