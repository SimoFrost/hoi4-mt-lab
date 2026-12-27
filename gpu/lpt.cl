inline int before(ulong a,uint i,ulong b,uint j){return a>b || (a==b && i<j);}
// Sort 512 entries per workgroup, padding with minimum priority.
__kernel void tiles(__global const ulong *v,__global uint *idx,uint n){
  __local ulong key[512];
  __local uint id[512];
  uint base=get_group_id(0)*512,t=get_local_id(0);
  for(uint i=t;i<512;i+=256){
    id[i]=base+i;key[i]=base+i<n?v[base+i]:0;
  }
  barrier(CLK_LOCAL_MEM_FENCE);
  for(uint k=2;k<=512;k*=2) for(uint s=k/2;s;s/=2){
    uint i=(t/s)*(2*s)+(t%s),j=i+s;
    ulong a=key[i],b=key[j];uint x=id[i],y=id[j];
    if(before(a,x,b,y)==((i&k)!=0)){
      key[i]=b;key[j]=a;id[i]=y;id[j]=x;
    }
    barrier(CLK_LOCAL_MEM_FENCE);
  }
  for(uint i=t;i<512;i+=256) if(base+i<n)idx[base+i]=id[i];
}
// Each key has a unique rank because its original index breaks ties.
__kernel void merge_tiles(__global const ulong *v,__global const uint *idx,__global uint *out,uint n){
  uint t=get_global_id(0);if(t>=n)return;
  uint x=idx[t],rank=t%512;ulong a=v[x];
  for(uint b=0;b<n;b+=512){
    if(b==t/512*512)continue;
    uint l=b,h=min(n,b+512);
    while(l<h){
      uint m=(l+h)/2,y=idx[m];
      if(before(v[y],y,a,x))l=m+1;else h=m;
    }
    rank+=l-b;
  }
  out[rank]=x;
}
