#pragma once

#include "core/config.hpp"

namespace hoi4mt::hooks {

// Pillar 4A: AVX2/SSE2 runtime-CPUID-dispatched zlib-ng drop-in bridge over hoi4.exe's legacy scalar zlib 1.2.8.
// 100% RFC-1950/1952 wire-compatible with vanilla .hoi4 saves and multiplayer transfers.
void install_compression_hooks(const core::Phase4Config& cfg);
void shutdown_compression_hooks();

} // namespace hoi4mt::hooks
