#pragma once
#include <algorithm>
#include <cstdint>
#include <utility>
#include <span>
namespace hoi4mt::core {
// One controller per worker. A batch of 32 waits limits oscillation.
struct SpinWindow {
    unsigned samples=0, hits=0, shift=0;
    int64_t budget(int64_t cap) const noexcept {
        if(cap<=0) return 0;
        return std::max<int64_t>(1,cap >> shift);
    }
    void observe(bool hit) noexcept {
        hits += unsigned(hit);
        if(++samples < 32) return;
        if(hits<=4 && shift<3) ++shift;
        else if(hits>=16 && shift) --shift;
        samples=hits=0;
    }
};
using CostIndex=std::pair<uint64_t,uint32_t>;
// Descending cost, ascending original index. Reject values too large to pack.
inline bool compact_order(std::span<const CostIndex> keys, std::span<uint64_t> buf) noexcept {
    if(keys.size()>4096 || keys.size()>buf.size()) return false;
    for(size_t i=0;i<keys.size();++i){
        const auto [cost,index]=keys[i];
        if((cost>>52)!=0 || index>=keys.size()) return false;
        buf[i]=(~cost<<12) | index;
    }
    std::sort(buf.begin(),buf.begin()+keys.size());
    return true;
}
inline uint32_t compact_index(uint64_t key) noexcept {return uint32_t(key&4095);}
}
