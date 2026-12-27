#pragma once

#include "core/config.hpp"

namespace hoi4mt::hooks {

// Atomically scans and installs all 5 CRT allocator hooks (_malloc_base, _calloc_base,
// _realloc_base, _free_base, _msize_base) routing hoi4.exe allocations to mimalloc.
// Returns true iff all 5 hooks were uniquely located and activated.
bool install_allocator_hooks(const core::AllocatorConfig& cfg);

} // namespace hoi4mt::hooks
