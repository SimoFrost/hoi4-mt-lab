#pragma once
#include <windows.h>
#include <cstdint>
#include <utility>
#include <vector>
#include <filesystem>
namespace hoi4mt::core {
// Called by serial AI dispatch only, never in DllMain. Device lifetime is
// process-wide: do not unload an OpenCL driver under the DLL loader lock.
class GpuLpt {
    using Open=int(*)(void**,char*);
    using Sort=int(*)(void*,const uint64_t*,uint32_t,uint32_t*);
    void* handle=nullptr;
    Sort sort_fn=nullptr;
    bool open(){
        wchar_t exe[32768];
        auto len=GetModuleFileNameW(nullptr,exe,32768);
        if(!len || len>=32768)return false;
        auto path=std::filesystem::path(exe).parent_path()/L"hoi4_lpt.dll";
        auto lib=LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(!lib)return false;
        auto init=reinterpret_cast<Open>(GetProcAddress(lib,"lpt_open"));
        sort_fn=reinterpret_cast<Sort>(GetProcAddress(lib,"lpt_sort"));
        return init && sort_fn && init(&handle,name)==0 && handle;
    }
public:
    static constexpr unsigned threshold=4096;
    char name[32]{};
    bool failed=false;
    uint64_t gpu=0,cpu=0;
    unsigned max_n=0;
    uint64_t cost[8192]{};
    uint32_t order[8192]{};
    bool dispatch(const std::vector<std::pair<uint64_t,uint32_t>>& keys){
        const auto n=keys.size();
        if(n>8192)return false;
        if(n>max_n)max_n=static_cast<unsigned>(n);
        ++cpu;
        if(n<threshold || failed)return false;
        if(!handle && !open()){failed=true;return false;}
        for(size_t i=0;i<n;++i)cost[i]=keys[i].first;
        if(sort_fn(handle,cost,static_cast<uint32_t>(n),order)!=0){failed=true;return false;}
        // Strict order plus n valid indices implies a complete permutation.
        for(size_t i=0;i<n;++i){
            auto x=order[i];
            if(x>=n){failed=true;return false;}
            if(i){
                auto prev=order[i-1];
                if(cost[prev]<cost[x] || (cost[prev]==cost[x] && prev>=x)){
                    failed=true;return false;
                }
            }
        }
        --cpu;++gpu;return true;
    }
};
}
