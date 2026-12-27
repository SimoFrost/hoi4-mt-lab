#include <windows.h>
#include <vector>
#include <random>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdint>
using namespace std;
using Key=pair<uint64_t,uint32_t>;
using Clock=chrono::steady_clock;
int main(){
 auto dll=LoadLibraryExW(L"hoi4_lpt.dll",nullptr,LOAD_LIBRARY_SEARCH_APPLICATION_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
 if(!dll){printf("DLL load error %lu\n",GetLastError());return 1;}
 auto init=(int(*)(void**,char*))GetProcAddress(dll,"lpt_open");
 auto run=(int(*)(void*,const uint64_t*,unsigned,unsigned*))GetProcAddress(dll,"lpt_sort");
 auto close=(void(*)(void*))GetProcAddress(dll,"lpt_close");
 if(!init||!run||!close)return 2;
 void* h=nullptr; char name[32]={};
 int e=init(&h,name); if(e){printf("OpenCL init %d\n",e);return 3;}
 printf("device=%s\n",name);
 mt19937_64 rng(42);
 puts("N cpu_us gpu_us cpu_p95 gpu_p95 trials");
 for(unsigned n:{3,64,128,200,256,400,511,512,513,1024,2048,4096,8192}){
  vector<uint64_t> x(n); vector<unsigned> y(n); vector<Key> a(n);
  vector<double> cpu,gpu;
  for(int r=-5;r<101;r++){
   for(auto& v:x)v=r==-5?0:r==-4?UINT64_MAX:r%3==0?rng()%17:rng();
   auto t=Clock::now();
   for(unsigned i=0;i<n;i++)a[i]={x[i],i};
   sort(a.begin(),a.end(),[](const Key& l,const Key& r){return l.first==r.first?l.second<r.second:l.first>r.first;});
   auto b=Clock::now();
   e=run(h,x.data(),n,y.data());if(e){printf("OpenCL error %d\n",e);close(h);return 4;}
   for(unsigned i=0;i<n;i++){
     if(y[i]>=n || (i && (x[y[i-1]]<x[y[i]] || (x[y[i-1]]==x[y[i]] && y[i-1]>=y[i])))){
       printf("invalid order n=%u\n",n);close(h);return 5;
     }
   }
   auto end=Clock::now();
   for(unsigned i=0;i<n;i++)if(a[i].second!=y[i]){puts("Mismatch");close(h);return 6;}
   if(r>=0){cpu.push_back(chrono::duration<double,micro>(b-t).count());gpu.push_back(chrono::duration<double,micro>(end-b).count());}
  }
  sort(cpu.begin(),cpu.end());sort(gpu.begin(),gpu.end());
  printf("%u %.2f %.2f %.2f %.2f 101\n",n,cpu[50],gpu[50],cpu[95],gpu[95]);
 }
 close(h);FreeLibrary(dll); puts("PASS");return 0;
}

