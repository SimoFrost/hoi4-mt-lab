#pragma once

#include "core/config.hpp"

namespace hoi4mt::hooks {

// Pillar 4B: Surgical zero-RNG, 0-LSB bit-exact core simulation leaf accelerators:
// - CFixedPoint::SqrtCore & CFixedPoint::SqrtInt thread-local exact memoization cache
// - CModifier::GetValue CPUID-dispatched SSE2/AVX2 fast lookup (Zydis auto-resolved global table)
// - CVariableMap::Find CPUID-dispatched SSE2/AVX2 inline Robin-Hood hash lookup
void install_phase4_leaf_hooks(const core::Phase4Config& cfg);
void shutdown_phase4_leaf_hooks();

} // namespace hoi4mt::hooks
