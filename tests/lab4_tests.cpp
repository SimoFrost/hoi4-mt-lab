#include "core/recovery.hpp"
#include "core/supply_split.hpp"
#include "core/lab4.hpp"
#include <chrono>
#include <iostream>
#include <random>
#include <vector>
#include <stdexcept>
using namespace hoi4mt::core;
void check(bool ok){if(!ok) throw std::runtime_error("lab4 mismatch");}
int main(int argc,char** argv){
    check(argc==2 && std::filesystem::is_regular_file(argv[1]));
    std::string warning;
    auto cfg=Config::load_or_create(argv[1],warning);
    check(warning.empty() && cfg.threading.adaptive_spin && cfg.threading.enable_hybrid_spin_wait
        && cfg.phase2.compact_lpt && cfg.phase2.enable_ai_lpt_scheduling);
    check(!Config{}.threading.adaptive_spin && !Config{}.phase2.compact_lpt);
    check(cfg.general.recovery_mode && cfg.phase3.speed5_budget_trial);
    auto legacy=cfg;
    legacy.general.recovery_mode=false;
    apply_recovery(legacy);
    check(legacy.phase3.speed5_budget_trial && legacy.phase2.enable_ai_lpt_scheduling);
    apply_recovery(cfg);
    check(!cfg.phase3.speed5_budget_trial && !cfg.phase3.enable_speed5_frame_pacing
        && cfg.phase3.speed5_alert_interval_ms==0 && cfg.phase3.speed5_max_ticks_per_frame==1
        && !cfg.phase3.enable_daily_dag_concurrency && !cfg.profiling.enable_hourly_breakdown
        && cfg.profiling.enable_tick_metrics && !cfg.threading.enable_topology_affinity
        && !cfg.threading.enable_hybrid_spin_wait && !cfg.phase2.enable_ai_lpt_scheduling
        && !cfg.threading.enable_dynamic_chunking && !cfg.phase2.enable_smart_pfor_batching);
    std::cout<<"PASS recovery and legacy mode\n";
    check(cfg.allocator.lazy_commit && !cfg.phase2.supply_split);
    check(supply_chunk(0xf51842,627,12,18)==11);
    check(supply_chunk(0xf51a63,627,12,18)==11);
    check(supply_chunk(0xf51843,627,12,18)==18);
    check(supply_chunk(0xf51842,627,0,18)==18);
    check(supply_chunk(0xf51842,511,12,18)==18);
    for(int n=512;n<=2048;++n) for(int t=2;t<=64;++t) {
        auto size=supply_chunk(0xf51842,n,t,32);
        check(size>=8 && size<=32);
    }
    SpinWindow w;
    auto batch=[&](int hits){for(int i=0;i<32;++i) w.observe(i<hits);};
    for(int expected:{80,40,20,10,10}){
        check(w.budget(80)==expected);
        batch(4);
    }
    check(w.budget(0)==0 && w.budget(1)==1);
    batch(15);
    for(int expected:{10,20,40,80,80}){
        check(w.budget(80)==expected);
        batch(16);
    }
    std::mt19937 rng(42);
    std::vector<uint64_t> buf(4096);
    std::vector<CostIndex> invalid={{1ULL<<52,0}};
    check(!compact_order(invalid,buf));
    invalid[0]={0,1};
    check(!compact_order(invalid,buf));
    invalid.resize(4097);
    check(!compact_order(invalid,buf));
    auto sort_old=[](auto& v){
        std::sort(v.begin(),v.end(),[](const auto& a,const auto& b){
            return a.first==b.first?a.second<b.second:a.first>b.first;
        });
    };
    for(unsigned n:{1,3,16,99,256,1024,4095,4096}){
        std::vector<CostIndex> v(n);
        for(int k=0;k<100;++k){
            for(unsigned i=0;i<n;++i) v[i]={k==0?(1ULL<<52)-1:rng()%unsigned(k+1),i};
            check(compact_order(v,buf));
            check(!compact_order(v,std::span(buf).first(n-1)));
            sort_old(v);
            for(unsigned i=0;i<n;++i) check(compact_index(buf[i])==v[i].second);
        }
    }
    std::cout<<"PASS spin, bounds and 800 order comparisons\n";
    for(unsigned n:{99,256,1024}){
        std::vector<std::vector<CostIndex>> inputs(128,std::vector<CostIndex>(n));
        for(auto& v:inputs) for(unsigned i=0;i<n;++i) v[i]={rng(),i};
        std::vector<CostIndex> tmp(n);
        auto bench=[&](bool packed){
            uint64_t sum=0;
            auto start=std::chrono::steady_clock::now();
            for(int k=0;k<8192;++k){
                tmp=inputs[k%128];
                if(packed) check(compact_order(tmp,buf));
                else sort_old(tmp);
                for(unsigned i=0;i<n;++i) sum=sum*31+(packed?compact_index(buf[i]):tmp[i].second);
            }
            auto ns=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count();
            std::cout<<n<<(packed?" packed ":" original ")<<ns/8192<<" ns/batch\n";
            return sum;
        };
        auto ref=bench(false);
        check(ref==bench(true));
    }
}
