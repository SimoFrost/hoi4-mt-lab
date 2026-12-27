#pragma once
#include <array>
#include <cstdint>
namespace hoi4mt::core {
struct SupplySample {
    int64_t wall;
    uint64_t cpu100ns,cycles;
    bool cpu_ok,cycles_ok;
};
struct SupplySite {
    uint32_t rva{};
    int job{};
    uint64_t calls{},items{},wall{},peak{},cpu{},cycles{},bad_cpu{},bad_cycles{};
};
struct SupplyWindow {
    std::array<SupplySite,48> sites{};
    unsigned used{},passes{},depth{},overflow{};
    SupplySample last{};
    uint32_t rva{};
    int job{},count{};
    void begin(SupplySample now) noexcept {
        if(depth++==0){ last=now;rva=0;job=-1;count=0; }
    }
    void mark(SupplySample now,uint32_t next,int type,int n) noexcept {
        if(depth!=1)return;
        unsigned i=0;
        while(i<used && (sites[i].rva!=rva || sites[i].job!=job))++i;
        if(i==sites.size())++overflow;
        else {
            if(i==used)++used;
            auto& s=sites[i];s.rva=rva;s.job=job;
            ++s.calls;
            if(count>0)s.items+=static_cast<uint64_t>(count);
            auto dt=static_cast<uint64_t>(now.wall-last.wall);
            s.wall+=dt;
            if(dt>s.peak)s.peak=dt;
            if(now.cpu_ok && last.cpu_ok && now.cpu100ns>=last.cpu100ns)s.cpu+=now.cpu100ns-last.cpu100ns;
            else ++s.bad_cpu;
            if(now.cycles_ok && last.cycles_ok && now.cycles>=last.cycles)s.cycles+=now.cycles-last.cycles;
            else ++s.bad_cycles;
        }
        last=now;rva=next;job=type;count=n;
    }
    bool end(SupplySample now) noexcept {
        if(!depth)return false;
        mark(now,0,-1,0);
        if(--depth)return false;
        return ++passes>=120;
    }
};
}
