#pragma once

namespace hoi4mt::proxy {

// Ensures System32\version.dll is loaded and all 17 export pointers are resolved.
// Safe to call concurrently from any thread; returns false only if system DLL cannot be loaded.
bool ensure_system_version_loaded() noexcept;

// Releases the real System32\version.dll module handle on process detach.
void unload_system_version() noexcept;

} // namespace hoi4mt::proxy
