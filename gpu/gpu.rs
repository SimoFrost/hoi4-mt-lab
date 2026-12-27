#![allow(non_snake_case)]
use std::{ffi::{c_void,CString},ptr::{null,null_mut},mem::size_of};
type P=*mut c_void;
type I=i32;
#[link(name="OpenCL",kind="raw-dylib")]
extern "system" {
 fn clGetPlatformIDs(n:u32,p:*mut P,c:*mut u32)->I;
 fn clGetDeviceIDs(p:P,t:u64,n:u32,d:*mut P,c:*mut u32)->I;
 fn clGetDeviceInfo(d:P,k:u32,s:usize,p:P,z:*mut usize)->I;
 fn clCreateContext(a:P,n:u32,d:*const P,f:P,u:P,e:*mut I)->P;
 fn clCreateCommandQueue(c:P,d:P,k:u64,e:*mut I)->P;
 fn clCreateProgramWithSource(c:P,n:u32,s:*const *const i8,l:*const usize,e:*mut I)->P;
 fn clBuildProgram(p:P,n:u32,d:*const P,o:*const i8,f:P,u:P)->I;
 fn clCreateKernel(p:P,s:*const i8,e:*mut I)->P;
 fn clCreateBuffer(c:P,f:u64,s:usize,h:P,e:*mut I)->P;
 fn clSetKernelArg(k:P,n:u32,s:usize,v:*const c_void)->I;
 fn clEnqueueWriteBuffer(q:P,m:P,b:u32,o:usize,s:usize,v:*const u64,n:u32,w:P,e:P)->I;
 fn clEnqueueReadBuffer(q:P,m:P,b:u32,o:usize,s:usize,v:*mut u32,n:u32,w:P,e:P)->I;
 fn clEnqueueNDRangeKernel(q:P,k:P,d:u32,o:*const usize,g:*const usize,l:*const usize,n:u32,w:P,e:P)->I;
 fn clFinish(q:P)->I;
 fn clReleaseCommandQueue(q:P)->I;
 fn clReleaseKernel(k:P)->I;
 fn clReleaseProgram(p:P)->I;
 fn clReleaseMemObject(m:P)->I;
 fn clReleaseContext(c:P)->I;
}
#[derive(Default)]
struct Gpu{ctx:P,q:P,p:P,k:[P;2],m:[P;3],name:[u8;32]}
impl Drop for Gpu{
 fn drop(&mut self){unsafe{
   if !self.q.is_null(){clFinish(self.q);clReleaseCommandQueue(self.q);}
   for k in self.k{if !k.is_null(){clReleaseKernel(k);}}
   for m in self.m{if !m.is_null(){clReleaseMemObject(m);}}
   if !self.p.is_null(){clReleaseProgram(self.p);}
   if !self.ctx.is_null(){clReleaseContext(self.ctx);}
 }}
}
fn ck(e:I)->Result<(),I>{if e==0{Ok(())}else{Err(e)}}
unsafe fn arg<T>(k:P,i:u32,v:&T)->Result<(),I>{
 ck(clSetKernelArg(k,i,size_of::<T>(),(v as *const T).cast()))
}
impl Gpu{
 unsafe fn init(&mut self)->Result<(),I>{
  let z=null_mut();let mut ps=[z;16];let mut count=0;
  ck(clGetPlatformIDs(16,ps.as_mut_ptr(),&mut count))?;
  let mut d=z;
  for p in ps.into_iter().take(count as usize){
   let mut dev=z;
   if clGetDeviceIDs(p,4,1,&mut dev,null_mut())==0{
    let mut name=[0u8;256];ck(clGetDeviceInfo(dev,0x102b,256,name.as_mut_ptr().cast(),null_mut()))?;
    if name.starts_with(b"NVIDIA"){d=dev; self.name[..31].copy_from_slice(&name[..31]);break;}
   }
  }
  if d.is_null(){return Err(-1)}
  let mut e=0;self.ctx=clCreateContext(z,1,&d,z,z,&mut e);ck(e)?;
  self.q=clCreateCommandQueue(self.ctx,d,0,&mut e);ck(e)?;
  let src=CString::new(include_str!("lpt.cl")).map_err(|_| -2)?;
  self.p=clCreateProgramWithSource(self.ctx,1,&src.as_ptr(),null(),&mut e);ck(e)?;
  ck(clBuildProgram(self.p,1,&d,null(),z,z))?;
  self.k[0]=clCreateKernel(self.p,c"tiles".as_ptr(),&mut e);ck(e)?;
  self.k[1]=clCreateKernel(self.p,c"merge_tiles".as_ptr(),&mut e);ck(e)?;
  for i in 0..3{self.m[i]=clCreateBuffer(self.ctx,1,8192*if i==0{8}else{4},z,&mut e);ck(e)?;}
  for k in self.k{arg(k,0,&self.m[0])?;arg(k,1,&self.m[1])?;}
  arg(self.k[1],2,&self.m[2])
 }
 unsafe fn run(&mut self,x:*const u64,n:u32,out:*mut u32)->Result<(),I>{
  let z=null_mut();let len=n as usize;
  // Blocking transfers ensure caller storage never outlives a failed enqueue.
  ck(clEnqueueWriteBuffer(self.q,self.m[0],1,0,len*8,x,0,z,z))?;
  let passes=if n<=512{1}else{2};
  for i in 0..passes{
   let g=if i==0{len.div_ceil(512)*256}else{len.div_ceil(256)*256};
   arg(self.k[i],2+i as u32,&n)?;
   ck(clEnqueueNDRangeKernel(self.q,self.k[i],1,null(),&g,&256,0,z,z))?;
  }
  ck(clEnqueueReadBuffer(self.q,self.m[passes],1,0,len*4,out,0,z,z))
 }
}
#[no_mangle]
pub unsafe extern "C" fn lpt_open(handle:*mut P,name:*mut u8)->I{
 if handle.is_null()||name.is_null(){return -30}
 let mut g=Box::<Gpu>::default();
 if let Err(e)=g.init(){return e}
 std::ptr::copy_nonoverlapping(g.name.as_ptr(),name,32);
 *handle=Box::into_raw(g).cast();0
}
#[no_mangle]
pub unsafe extern "C" fn lpt_sort(h:P,x:*const u64,n:u32,out:*mut u32)->I{
 if h.is_null()||x.is_null()||out.is_null()||n==0||n>8192{return -30}
 match (*(h as *mut Gpu)).run(x,n,out){Ok(())=>0,Err(e)=>e}
}
#[no_mangle]
pub unsafe extern "C" fn lpt_close(h:P){if !h.is_null(){drop(Box::from_raw(h as *mut Gpu));}}
