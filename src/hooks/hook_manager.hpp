#pragma once

#include <filesystem>

namespace hoi4mt::hooks {

// Master lifecycle entrypoints invoked from DllMain (only when host process == hoi4.exe).
void initialize_plugin(const std::filesystem::path& game_dir);
void shutdown_plugin();

// Lock-free uptime check called from HourlyUpdate to clear crash counter without spawning a DllMain thread.
void check_and_mark_stable_uptime() noexcept;

} // namespace hoi4mt::hooks
