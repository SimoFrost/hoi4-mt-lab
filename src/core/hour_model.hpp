#pragma once
#include <algorithm>
#include <cstdint>
namespace hoi4mt::core {
// Predict the next hour from the last three days at the same phase.
// A long gap, skipped tick or irregular daily boundary starts a fresh history.
struct BudgetGuard {
    unsigned samples=0, late=0;
    void record(bool over) noexcept { ++samples; late+=over; }
    bool blocked() const noexcept { return samples>=8 && late*4>=samples*3; }
};
struct HourModel {
    struct Bucket {
        double a=0,b=0,c=0;
        void push(double t) noexcept {a=b;b=c;c=t;}
        double estimate(double ema) const noexcept {
            if(a<=0 || b<=0 || c<=0 || ema<=0) return ema;
            const double lo=std::min({a,b,c}),hi=std::max({a,b,c});
            const double mid=a+b+c-lo-hi;
            if(hi>1.5*lo) return ema;
            return std::clamp(mid*1.08,ema*0.65,ema*1.5);
        }
    } slots[24]{};
    uint64_t last=0;
    unsigned phase=0;
    bool synced=false;
    double observe(uint64_t seq,bool daily,double ms,double ema,bool gap) noexcept {
        if(gap || seq!=last+1 || ms<=0) *this=HourModel{};
        last=seq;
        if(daily){
            if(synced && phase!=23) *this=HourModel{};
            last=seq; synced=true; phase=0;
            return ema;
        }
        if(!synced || phase>=23){synced=false;return ema;}
        slots[++phase].push(ms);
        if(phase==23) return ema;
        return slots[phase+1].estimate(ema);
    }
};
}
