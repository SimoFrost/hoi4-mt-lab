#pragma once

#include "core/config.hpp"

#include <filesystem>

namespace hoi4mt::hooks {

// Pillar 4A: Zero-signature Phase-0 Startup VFS IAT Cache (GetFileAttributesExW + FindFirstFileW negative dir cache).
// Strictly caches ONLY read-only game & Steam Workshop mod directories; NEVER touches Documents/saves/logs.
// Automatically detaches IAT hooks and frees 100% of cache memory on the 1st simulation HourlyUpdate!
void install_startup_vfs_hooks(const core::Phase4Config& cfg, const std::filesystem::path& game_dir);

// Called on the 1st HourlyUpdate (and on shutdown) to restore IAT entries and reclaim all cache memory.
void detach_startup_vfs_hooks() noexcept;

} // namespace hoi4mt::hooks
