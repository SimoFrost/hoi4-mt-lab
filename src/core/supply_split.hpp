#pragma once
#include <cstdint>
#include <algorithm>
namespace hoi4mt::core {
// Opt-in for two job_type 1 return sites seen in the 1.20.2.1 supply trace.
inline int supply_chunk(uintptr_t site,int count,int workers,int original) noexcept {
    if ((site!=0xf51842 && site!=0xf51a63) || count<512 || count>2048 ||
        workers<2 || workers>64 || original<=8) return original;
    const int parts=workers*5;
    return std::min(original,std::max(8,(count+parts-1)/parts));
}
}
