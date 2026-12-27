#pragma once
#include "core/supply_window.hpp"
#include "core/logger.hpp"
#include "profiling/trace_profiler.hpp"
#include <windows.h>
namespace hoi4mt::hooks {
inline thread_local core::SupplyWindow supply_window{};
inline core::SupplySample supply_clock() noexcept {
    FILETIME start{},exit{},kernel{},user{};
    ULONG64 cycles=0;
    auto thread=GetCurrentThread();
    const bool cpu=GetThreadTimes(thread,&start,&exit,&kernel,&user)!=0;
    const bool ok=QueryThreadCycleTime(thread,&cycles)!=0;
    auto ft=[](FILETIME t){return (uint64_t(t.dwHighDateTime)<<32)|t.dwLowDateTime;};
    return {profiling::TraceProfiler::qpc_now(),ft(kernel)+ft(user),cycles,cpu,ok};
}
inline void report_supply() {
    auto& w=supply_window;
    const double units=1000.0/static_cast<double>(profiling::TraceProfiler::instance().qpc_frequency());
    double total=0;
    for(unsigned i=0;i<w.used;++i)total+=double(w.sites[i].wall);
    const auto h=profiling::TraceProfiler::instance().hourly_seq();
    core::log_info("[SupplyWindow] hour={} passes={} sites={} dropped={} ms/pass={:.4f}",h,w.passes,w.used,w.overflow,total*units/w.passes);
    for(unsigned i=0;i<w.used;++i){
        const auto& s=w.sites[i];
        const double calls=static_cast<double>(s.calls);
        core::log_info("[SupplyStage] hour={} rva={:#010x} job={} calls={} items={:.1f} ms/pass={:.5f} share={:.2f} caller_ms/pass={:.5f} caller_Mcycles/pass={:.5f} max_ms={:.4f}",
            h,s.rva,s.job,s.calls,double(s.items)/calls,double(s.wall)*units/w.passes,
            total>0 ? 100.0*double(s.wall)/total : 0.0,
            s.bad_cpu ? -1.0 : double(s.cpu)*0.0001/w.passes,
            s.bad_cycles ? -1.0 : double(s.cycles)*0.000001/w.passes,double(s.peak)*units);
    }
    w={};
}
}
