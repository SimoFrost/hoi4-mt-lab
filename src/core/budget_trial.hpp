#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
namespace hoi4mt::core {
// One finite crossover on single-player speed 5. Measure the boundary-to-boundary
// elapsed time, including rendering and daily processing. No per-hour prediction.
struct BudgetTrial {
    static constexpr int sequence[8]={60,100,100,60,100,60,60,100};
    std::array<double,8> ms{};
    int block=0, days=0, hours=0, winner=0, rejected=0;
    bool synced=false, clean=true;
    int64_t last=0, start=0;
    int budget() const noexcept {return winner ? winner : sequence[block];}
    double score(int value) const noexcept {
        std::array<double,4> v{};int j=0;
        for(int i=0;i<8;i++)if(sequence[i]==value)v[j++]=ms[i];
        std::sort(v.begin(),v.end());
        return (v[1]+v[2])*0.5;
    }
    // Return true only at a completed five-day boundary.
    bool add(int64_t now,int64_t freq,bool valid,bool daily) noexcept {
        if(winner || freq<=0)return false;
        if(!valid || (last && (now<=last || now-last>=2*freq)))clean=false;
        last=now;
        ++hours;
        if(!daily)return false;
        const bool accept=synced && clean && hours==24;
        if(synced && !accept)++rejected;
        const double dt=double(now-start)*1000.0/double(freq);
        start=now;hours=0;clean=true;synced=true;
        if(!accept)return false;
        ms[block]+=dt;
        if(++days!=5)return false;
        days=0;
        if(++block==8)winner=score(100)<score(60)?100:60;
        return true;
    }
};
}
