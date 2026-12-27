#pragma once

#include "core/config.hpp"

namespace hoi4mt::hooks {

// Installs Phase 2 optimizations:
// - Read-Only Phase Trigger/Adjacency Epoch Cache (adjacency_check, is_valid_targetA/B)
// - EMA Longest-Processing-Time-First (LPT) AI country scheduling (CAICore.update_parallel + ai_update)
void install_phase2_hooks(const core::Config& cfg);

void shutdown_phase2_hooks();

// Returns true if Phase 2 already owns the hooks on Supply (0xf4f230) or AIUpdate (0x1ee730)
// so profiler_hooks avoids double-hooking them.
bool phase2_owns_supply_hook() noexcept;
bool phase2_owns_ai_hook() noexcept;

// Returns the currently active read-only parallel Epoch ID (0 outside Supply/AI passes).
// Shared with Phase 3 overhaul mod trigger caches so all pure read-only caches stay 100% epoch-synchronized.
uint64_t active_readonly_epoch() noexcept;

} // namespace hoi4mt::hooks
