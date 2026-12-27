#include "../src/core/gpu_lpt.hpp"
#include <cstdio>
#include <algorithm>
#include <random>
int main(int argc,char**){
 hoi4mt::core::GpuLpt g;
 std::mt19937_64 r(2026);
 for(unsigned n:{3,128,2048,4095,4096,4097,5100,8191,8192}){
   for(int t=0;t<15;t++){
     std::vector<std::pair<uint64_t,uint32_t>> v;
     for(unsigned i=0;i<n;i++)v.emplace_back(t==0?0:t%2?r()%50:r(),i);
     bool ok=g.dispatch(v);
     if(ok!=(n>=4096 && argc==1))return 1;
     if(ok){
       std::sort(v.begin(),v.end(),[](auto a,auto b){return a.first!=b.first?a.first>b.first:a.second<b.second;});
       for(unsigned i=0;i<n;i++)if(v[i].second!=g.order[i])return 2;
     }
   }
 }
 printf("PASS CPU=%llu GPU=%llu fallback=%d device=%s\n",g.cpu,g.gpu,g.failed,g.name);
}
