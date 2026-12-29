#include <windows.h>
#include <psapi.h>
#include <mimalloc.h>
#include <cstdio>
#include <chrono>
#include <vector>
int main(int argc,char** argv) {
    if(argc!=2) return 1;
    const int eager=argv[1][0]=='1';
    mi_option_set(mi_option_eager_commit,eager);
    if(mi_option_get(mi_option_eager_commit)!=eager) return 2;
    using namespace std::chrono;
    std::vector<void*> blocks;
    auto start=steady_clock::now();
    for(int i=0;i<2048;i++){
        auto p=mi_malloc(65536);
        if(!p) return 3;
        memset(p,i,65536);
        blocks.push_back(p);
    }
    auto us=duration_cast<microseconds>(steady_clock::now()-start).count();
    PROCESS_MEMORY_COUNTERS_EX m{};
    if(!GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m),sizeof(m)))return 4;
    for(int i=0;i<2048;++i){
        if(static_cast<unsigned char*>(blocks[i])[65535]!=(i&255))return 5;
        mi_free(blocks[i]);
    }
    printf("eager=%d private_KiB=%zu working_KiB=%zu alloc_touch_us=%lld\n",eager,m.PrivateUsage>>10,m.WorkingSetSize>>10,static_cast<long long>(us));
}
