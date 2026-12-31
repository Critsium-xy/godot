#include "phaselab12.h"
#include <wrl/client.h>
#include <cmath>
#include <cstring>
#include <algorithm>
#include <new>
#include <memory>
using Microsoft::WRL::ComPtr;
namespace phaselab12 {
namespace {
#include "dxil.inl"
struct Pos {float x,y,w,h;};
struct Upload {Pos p[8];int offset[8];};
struct Push {int extent[4],meta[4];float optics[4],motion[4],response[4],time[4];int flags[4];};
static_assert(sizeof(Push)==112&&sizeof(Upload)==160);
void check(HRESULT hr){if(FAILED(hr))throw hr;}
// Reject incompatible typed views before writing any host-visible descriptors.
bool sampleable(DXGI_FORMAT storage,DXGI_FORMAT view){
 switch(storage){
 case DXGI_FORMAT_R32_TYPELESS:return view==DXGI_FORMAT_R32_FLOAT;
 case DXGI_FORMAT_R16_TYPELESS:return view==DXGI_FORMAT_R16_FLOAT||view==DXGI_FORMAT_R16_UNORM||view==DXGI_FORMAT_R16_SNORM;
 case DXGI_FORMAT_R8_TYPELESS:return view==DXGI_FORMAT_R8_UNORM||view==DXGI_FORMAT_R8_SNORM;
 case DXGI_FORMAT_R24G8_TYPELESS:return view==DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
 case DXGI_FORMAT_R32G8X24_TYPELESS:return view==DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
 case DXGI_FORMAT_R32G32_TYPELESS:return view==DXGI_FORMAT_R32G32_FLOAT;
 case DXGI_FORMAT_R16G16_TYPELESS:return view==DXGI_FORMAT_R16G16_FLOAT||view==DXGI_FORMAT_R16G16_SNORM||view==DXGI_FORMAT_R16G16_UNORM;
 case DXGI_FORMAT_R8G8B8A8_TYPELESS:return view==DXGI_FORMAT_R8G8B8A8_UNORM||view==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
 case DXGI_FORMAT_R16G16B16A16_TYPELESS:return view==DXGI_FORMAT_R16G16B16A16_FLOAT||view==DXGI_FORMAT_R16G16B16A16_UNORM;
 case DXGI_FORMAT_R32G32B32A32_TYPELESS:return view==DXGI_FORMAT_R32G32B32A32_FLOAT;
 case DXGI_FORMAT_B8G8R8A8_TYPELESS:return view==DXGI_FORMAT_B8G8R8A8_UNORM||view==DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
 case DXGI_FORMAT_R10G10B10A2_TYPELESS:return view==DXGI_FORMAT_R10G10B10A2_UNORM;
 }
 if(storage!=view)return false;
 switch(view){
 case DXGI_FORMAT_R32_FLOAT:case DXGI_FORMAT_R16_FLOAT:case DXGI_FORMAT_R16_UNORM:case DXGI_FORMAT_R16_SNORM:
 case DXGI_FORMAT_R8_UNORM:case DXGI_FORMAT_R8_SNORM:case DXGI_FORMAT_R8G8_UNORM:case DXGI_FORMAT_R8G8_SNORM:
 case DXGI_FORMAT_R32G32_FLOAT:case DXGI_FORMAT_R16G16_FLOAT:case DXGI_FORMAT_R16G16_UNORM:case DXGI_FORMAT_R16G16_SNORM:
 case DXGI_FORMAT_R11G11B10_FLOAT:case DXGI_FORMAT_R10G10B10A2_UNORM:case DXGI_FORMAT_R9G9B9E5_SHAREDEXP:
 case DXGI_FORMAT_R8G8B8A8_UNORM:case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:case DXGI_FORMAT_R8G8B8A8_SNORM:
 case DXGI_FORMAT_B8G8R8A8_UNORM:case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
 case DXGI_FORMAT_R16G16B16A16_FLOAT:case DXGI_FORMAT_R16G16B16A16_UNORM:case DXGI_FORMAT_R16G16B16A16_SNORM:
 case DXGI_FORMAT_R32G32B32A32_FLOAT:return true;
 default:return false;
 }
}
void sync(ID3D12GraphicsCommandList* list){
 D3D12_RESOURCE_BARRIER b{};b.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;
 list->ResourceBarrier(1,&b);
}
}
struct Pipelines {
 Config key;
 ComPtr<ID3D12RootSignature> root;
 static constexpr unsigned echoBase=14; // Includes reserved audit slots 10 through 13.
 static constexpr unsigned presetCount=7; // Three fixed/variable pairs and the low-scale Quality specialization.
 ComPtr<ID3D12PipelineState> states[echoBase+presetCount];
};
struct Context {
 Config cfg;
 ComPtr<ID3D12Device> device;
 std::shared_ptr<Pipelines> shared;
 bool built=false;
 uint64_t total=0;
#ifdef PL_DX12_AUDIT
 static constexpr unsigned pipelineCount=14;
 unsigned diagnostic=3;
 ID3D12QueryHeap* stamps=nullptr; // Borrowed only during dispatch recording.
#else
 static constexpr unsigned pipelineCount=12;
#endif
 ComPtr<ID3D12Resource> buffers[5];
 ComPtr<ID3D12DescriptorHeap> heap,clear;
 unsigned step=0;unsigned char* upload=nullptr;
 int sequence=0,count=0,kind=-1;Upload state{};
 D3D12_CPU_DESCRIPTOR_HANDLE cpu(unsigned i){
  auto h=heap->GetCPUDescriptorHandleForHeapStart();h.ptr+=SIZE_T(step)*i;return h;
 }
 D3D12_GPU_DESCRIPTOR_HANDLE gpu(unsigned i){
  auto h=heap->GetGPUDescriptorHandleForHeapStart();h.ptr+=UINT64(step)*i;return h;
 }
 ~Context(){if(upload)buffers[4]->Unmap(0,nullptr);}
};
uint64_t allocatedBytes(const Context* c) noexcept{return c?c->total:0;}
bool builtPipelines(const Context* c) noexcept{return c&&c->built;}
void destroy(Context* c) noexcept {delete c;}
#ifdef PL_DX12_AUDIT
void setAudit(Context* c,unsigned variant,ID3D12QueryHeap* heap) noexcept {
 c->diagnostic=variant;c->stamps=heap;
}
#endif
HRESULT create(const Config& d,Context** out) noexcept {
 if(!out)return E_INVALIDARG;*out=nullptr;
 if(!d.device||!d.maxWidth||!d.maxHeight||d.maxWidth>d.width||d.maxHeight>d.height||
    d.width>16384||d.height>16384||d.framesInFlight<1||d.framesInFlight>16||d.history<2||d.history>8)return E_INVALIDARG;
 auto c=new(std::nothrow) Context{};if(!c)return E_OUTOFMEMORY;
 c->cfg=d;c->device=d.device;
 try{
  auto dev=d.device;
  static thread_local std::weak_ptr<Pipelines> cache;
  c->shared=cache.lock();
  if(!c->shared||c->shared->key.device!=dev||c->shared->key.hdr!=d.hdr||
     c->shared->key.allowSharpening!=d.allowSharpening||c->shared->key.history!=d.history){
   c->shared=std::make_shared<Pipelines>();
   c->shared->key=d;
   D3D12_ROOT_PARAMETER p[7]{};
   p[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;p[0].Constants={0,0,28};
   for(int j=0;j<5;j++){
    p[j+1].ParameterType=j==4?D3D12_ROOT_PARAMETER_TYPE_SRV:D3D12_ROOT_PARAMETER_TYPE_UAV;
    p[j+1].Descriptor={UINT(j),0};
   }
   D3D12_DESCRIPTOR_RANGE ranges[]={{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,4,5,0,0},{D3D12_DESCRIPTOR_RANGE_TYPE_UAV,1,9,0,4},{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,3,10,0,5}};
   p[6].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;p[6].DescriptorTable={3,ranges};
   D3D12_ROOT_SIGNATURE_DESC sig{7,p,0,nullptr,D3D12_ROOT_SIGNATURE_FLAG_NONE};
   ComPtr<ID3DBlob> blob,errors;
   // Godot loads the D3D12 runtime dynamically. Do not add an import to Vulkan-only launches.
   const HMODULE runtime=GetModuleHandleW(L"d3d12.dll");
   const auto serialize=runtime?reinterpret_cast<PFN_D3D12_SERIALIZE_ROOT_SIGNATURE>(GetProcAddress(runtime,"D3D12SerializeRootSignature")):nullptr;
   if(!serialize)return destroy(c),E_NOINTERFACE;
   check(serialize(&sig,D3D_ROOT_SIGNATURE_VERSION_1,&blob,&errors));
   check(dev->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),IID_PPV_ARGS(&c->shared->root)));
  #define BC(C) {C,sizeof(C)}
   // Keep the 7.0 specialized DXIL only in the profiling executable. The
   // shipping fixed-size Pair shader is identical to 6.9 resolveFixed.
   const D3D12_SHADER_BYTECODE programs[2][Context::pipelineCount]={
    {BC(input0),BC(light0),BC(resolve0),BC(sharpen0),BC(meter0),BC(lightFixed0),BC(resolveFixed0),BC(fastFullFixed0),BC(guard0),BC(guardFixed0),
     BC(pairMaskFixed0),BC(fastMaskFixed0),
#ifdef PL_DX12_AUDIT
     BC(plainFixed0),BC(fastFixed0),
#endif
    },
    {BC(input2),BC(light2),BC(resolve2),BC(sharpen2),BC(meter2),BC(lightFixed2),BC(resolveFixed2),BC(fastFullFixed2),BC(guard2),BC(guardFixed2),
#ifdef PL_DX12_AUDIT
     BC(pairMaskFixed2),BC(fastMaskFixed2),BC(plainFixed2),BC(fastFixed2),
#endif
    },
   };
   const D3D12_SHADER_BYTECODE echoPrograms[]={BC(echoFixed2),BC(echo2),BC(pulseFixed2),BC(pulse2),BC(qualityFixed2),BC(quality2),BC(qualityLowFixed2)};
  #undef BC
   for(unsigned j=0;j<Context::pipelineCount;j++){
   #ifndef PL_DX12_AUDIT
    if((d.hdr&&j>=10)||(!d.hdr&&j==7))continue;
#endif
    if(j==3&&!d.allowSharpening)continue;
    D3D12_COMPUTE_PIPELINE_STATE_DESC state{};state.pRootSignature=c->shared->root.Get();state.CS=programs[d.hdr?1:0][j];
    check(dev->CreateComputePipelineState(&state,IID_PPV_ARGS(&c->shared->states[j])));
   }
   if(d.hdr){
    static_assert(sizeof(echoPrograms)/sizeof(*echoPrograms)==Pipelines::presetCount);
    for(unsigned j=0;j<Pipelines::presetCount;j++){
     D3D12_COMPUTE_PIPELINE_STATE_DESC state{};
     state.pRootSignature=c->shared->root.Get();
     state.CS=echoPrograms[j];
     check(dev->CreateComputePipelineState(&state,IID_PPV_ARGS(&c->shared->states[Pipelines::echoBase+j])));
    }
   }
   cache=c->shared;c->built=true;
  }
  auto type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
  c->step=dev->GetDescriptorHandleIncrementSize(type);
  D3D12_DESCRIPTOR_HEAP_DESC hd{type,d.framesInFlight*8+1,D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
  check(dev->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&c->heap)));
  hd.NumDescriptors=1;hd.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
  check(dev->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&c->clear)));
  UINT64 inSlice=UINT64((d.maxWidth+3u)&~3u)*((d.maxHeight+3u)&~3u);
  UINT64 n=inSlice*d.history,area=UINT64((d.width+3u)&~3u)*((d.height+3u)&~3u);
  UINT64 sizes[]={n*8,n*4,area*16,4+4ull*((d.maxWidth+7)/8)*((d.maxHeight+7)/8)+(d.allowSharpening?area*8:0),256ull*d.framesInFlight};
  for(int i=0;i<5;i++){
   if(sizes[i]>0xfffffffcu)return destroy(c),E_INVALIDARG;
   D3D12_HEAP_PROPERTIES hp{};hp.Type=i==4?D3D12_HEAP_TYPE_UPLOAD:D3D12_HEAP_TYPE_DEFAULT;
   D3D12_RESOURCE_DESC rd{};rd.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;rd.Width=sizes[i];
   rd.Height=rd.DepthOrArraySize=rd.MipLevels=rd.SampleDesc.Count=1;rd.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
   if(i!=4)rd.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
   c->total+=dev->GetResourceAllocationInfo(0,1,&rd).SizeInBytes;
   check(dev->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&rd,i==4?D3D12_RESOURCE_STATE_GENERIC_READ:D3D12_RESOURCE_STATE_UNORDERED_ACCESS,nullptr,IID_PPV_ARGS(&c->buffers[i])));
  }
  D3D12_RANGE empty{0,0};check(c->buffers[4]->Map(0,&empty,reinterpret_cast<void**>(&c->upload)));
  D3D12_UNORDERED_ACCESS_VIEW_DESC z{};z.Format=DXGI_FORMAT_R32_TYPELESS;z.ViewDimension=D3D12_UAV_DIMENSION_BUFFER;
  z.Buffer.NumElements=UINT(area*4);z.Buffer.Flags=D3D12_BUFFER_UAV_FLAG_RAW;
  auto clear=c->clear->GetCPUDescriptorHandleForHeapStart();
  dev->CreateUnorderedAccessView(c->buffers[2].Get(),nullptr,&z,clear);
  dev->CopyDescriptorsSimple(1,c->cpu(8*d.framesInFlight),clear,type);
  *out=c;return S_OK;
 }catch(HRESULT hr){destroy(c);return hr;}catch(...){destroy(c);return E_FAIL;}
}
HRESULT dispatch(Context* c,const Frame& f,bool validateOnly) noexcept {
 if(!c||(!validateOnly&&!f.cmd)||!f.output)return E_INVALIDARG;
 auto& d=c->cfg;unsigned w=f.width,h=f.height;
 if(!validateOnly&&f.cmd->GetType()!=D3D12_COMMAND_LIST_TYPE_DIRECT&&f.cmd->GetType()!=D3D12_COMMAND_LIST_TYPE_COMPUTE)return E_INVALIDARG;
 ID3D12DescriptorHeap* restore[2]{};UINT restoreCount=0;
 auto addHeap=[&](ID3D12DescriptorHeap* heap,D3D12_DESCRIPTOR_HEAP_TYPE t){
  if(!heap)return true;
  auto info=heap->GetDesc();
  if(info.Type!=t||!(info.Flags&D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE))return false;
  restore[restoreCount++]=heap;return true;
 };
 if(!addHeap(f.restoreResources,D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV)||
    !addHeap(f.restoreSamplers,D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER)||!std::isfinite(f.reactiveGain)||f.reactiveGain<0)return E_INVALIDARG;
 using K=Frame::Kernel;
 bool guard=f.automatic==Reactive::Guard;
 bool echo=f.kernel>=K::Echo&&f.kernel<=K::Quality;
 if(echo&&(!d.hdr||d.history!=8||f.reactive.image||f.automatic!=Reactive::Off||
           !(f.stability>=0&&f.stability<=1)))return E_INVALIDARG;
 if(unsigned(f.kernel)>unsigned(K::Quality)||(guard&&f.kernel!=K::Auto)||
    (f.kernel==K::Fast&&f.automatic!=Reactive::Off))return E_INVALIDARG;
 if(!w||!h||w>d.maxWidth||h>d.maxHeight||f.slot>=d.framesInFlight||unsigned(f.automatic)>3||
    (f.autoExposure&&f.exposure.image)||!(f.preExposure>0)||(!d.hdr&&f.preExposure!=1)||
    !(f.nearZ>0)||!(f.farZ==0||f.farZ>f.nearZ)||f.sharpness<0||f.sharpness>1||
    (!d.allowSharpening&&f.sharpness>0)||f.frameTimeMs<0||f.halfLifeMs<0||
    f.threshold<0||f.tcScale<0||f.reactScale<0||f.reactMax<0||f.reactMax>1)return E_INVALIDARG;
 for(float v:{f.jitterX,f.jitterY,f.nearZ,f.farZ,f.preExposure,f.sharpness,f.scaleX,f.scaleY,f.frameTimeMs,f.halfLifeMs,f.threshold,f.tcScale,f.reactScale,f.reactMax})if(!std::isfinite(v))return E_INVALIDARG;
 auto match=[](const D3D12_RESOURCE_DESC& a,unsigned x,unsigned y){
  return a.Dimension==D3D12_RESOURCE_DIMENSION_TEXTURE2D&&a.SampleDesc.Count==1&&a.DepthOrArraySize==1&&a.Width>=x&&a.Height>=y;
 };
 auto dst=f.output->GetDesc();
 if(!match(dst,d.width,d.height)||dst.Width!=d.width||dst.Height!=d.height||(dst.Format!=DXGI_FORMAT_R16G16B16A16_FLOAT&&dst.Format!=DXGI_FORMAT_R16G16B16A16_TYPELESS)||
   !(dst.Flags&D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS))return E_INVALIDARG;
 Texture src[]={f.color,f.depth,f.motion,f.reactive,{},f.composition,guard||f.automatic==Reactive::Off?Texture{}:f.opaque,f.exposure};
 unsigned base=f.slot*8;
 for(unsigned j=0;j<8;j++){
  if(j==4)continue;
  if(!src[j].image){
   if(j<3||(j==6&&!guard&&f.automatic!=Reactive::Off))return E_INVALIDARG;
   src[j]=f.color;
  }
  auto a=src[j].image->GetDesc();
  bool full=j==2&&f.displayMotion;
  if(src[j].image==f.output||!match(a,j==7?1:full?d.width:w,j==7?1:full?d.height:h)||
    (j==7&&f.exposure.image&&(a.Width!=1||a.Height!=1))||(a.Flags&D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE))return E_INVALIDARG;
  if(src[j].format==DXGI_FORMAT_UNKNOWN)src[j].format=a.Format;
  if(!sampleable(a.Format,src[j].format))return E_INVALIDARG;
 }
 if(!std::isfinite(f.cameraScale)||f.cameraScale<0)return E_INVALIDARG;
    if(validateOnly)return S_OK;
 auto dev=c->device.Get();auto cmd=f.cmd;
 for(unsigned j=0;j<8;j++){
  if(j==4){
   D3D12_UNORDERED_ACCESS_VIEW_DESC u{};u.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;u.ViewDimension=D3D12_UAV_DIMENSION_TEXTURE2D;
   dev->CreateUnorderedAccessView(f.output,nullptr,&u,c->cpu(base+j));continue;
  }
  D3D12_SHADER_RESOURCE_VIEW_DESC v{};v.Format=src[j].format;v.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
  v.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;v.Texture2D.MipLevels=1;
  dev->CreateShaderResourceView(src[j].image,&v,c->cpu(base+j));
 }
 auto heap=c->heap.Get();cmd->SetDescriptorHeaps(1,&heap);sync(cmd);
 int kind=(echo?16:0)|(guard?8:0)|int(f.automatic==Reactive::Layers)|(f.autoExposure?2:f.exposure.image?4:0);
 if(c->kind!=kind||f.reset||!c->sequence||c->sequence>=0x3ffffffe){
  c->kind=kind;c->sequence=c->count=0;UINT zero[4]{};
  cmd->ClearUnorderedAccessViewUint(c->gpu(8*d.framesInFlight),c->clear->GetCPUDescriptorHandleForHeapStart(),c->buffers[2].Get(),zero,0,nullptr);
  sync(cmd);
 }
 auto& s=c->state;float jx=0,jy=0;
 if(f.jitteredMotion&&c->count){jx=f.jitterX+s.p[0].x*w/s.p[0].w;jy=f.jitterY+s.p[0].y*h/s.p[0].h;}
 // Save the outgoing phase before shifting the position history.
 const auto outgoing=s.p[7];
 bool repeatPhase=echo&&c->sequence>=8&&outgoing.w==w&&outgoing.h==h&&
         std::abs(outgoing.x+f.jitterX)<1.e-5f&&std::abs(outgoing.y+f.jitterY)<1.e-5f;
 for(int k=7;k>0;k--)s.p[k]=s.p[k-1];
 s.p[0]={-f.jitterX,-f.jitterY,float(w),float(h)};
 int inSliceInt=int(((d.maxWidth+3u)&~3u)*((d.maxHeight+3u)&~3u));
 Push pc={{int(d.width),int(d.height),int(w),int(h)},{++c->sequence,int(d.history),inSliceInt,4},
  {f.nearZ,f.farZ?f.nearZ/f.farZ:0.f,f.preExposure,f.reactiveGain},{f.scaleX*(f.displayMotion?float(w)/d.width:1.f),f.scaleY*(f.displayMotion?float(h)/d.height:1.f),jx,jy},
  {f.threshold,f.tcScale,f.reactScale,f.reactMax},{f.frameTimeMs,f.cameraScale>0?f.cameraScale:f.halfLifeMs,float(w)/d.width,float(h)/d.height},
  {(f.linearZ?1:f.reversedZ?2:0)|(f.reactive.image?8:0)|(f.adaptiveWindow?0:64)|(f.displayMotion?128:0)|(f.composition.image?256:0)|
   (f.autoExposure?512:0)|(f.exposure.image?1024:0)|(f.automatic==Reactive::Mask?2048:f.automatic==Reactive::Layers?4096:0),c->count,1,0}};
 if(echo)pc.response[0]=f.stability;
 if(repeatPhase)pc.flags[0]|=131072;
 pc.flags[0]|=(f.orthogonal?8192:0)|(f.coverage?16384:0)|(f.sceneReactive?32768:0)|(f.cameraScale>0?65536:0);
 if(f.sharpness>0)std::memcpy(&pc.flags[3],&f.sharpness,4);
 for(int k=0;k<=c->count;k++)s.offset[k]=((c->sequence-k)%pc.meta[1])*pc.meta[2];
 bool varying=false;for(int k=1;k<=c->count;k++)varying|=s.p[k].w!=w||s.p[k].h!=h;
 c->count=std::min(c->count+1,int(d.history)-1);
 std::memcpy(c->upload+256*f.slot,&s,sizeof(s));
 cmd->SetComputeRootSignature(c->shared->root.Get());cmd->SetComputeRoot32BitConstants(0,28,&pc,0);
 for(unsigned i=0;i<4;i++)cmd->SetComputeRootUnorderedAccessView(1+i,c->buffers[i]->GetGPUVirtualAddress());
 cmd->SetComputeRootShaderResourceView(5,c->buffers[4]->GetGPUVirtualAddress()+256*f.slot);
 cmd->SetComputeRootDescriptorTable(6,c->gpu(base));
 auto run=[&](int p,unsigned x,unsigned y){
  cmd->SetPipelineState(c->shared->states[p].Get());cmd->Dispatch((x+7)/8,(y+7)/8,1);sync(cmd);
 };
 auto mark=[&](unsigned index){
#ifdef PL_DX12_AUDIT
  if(c->stamps)cmd->EndQuery(c->stamps,D3D12_QUERY_TYPE_TIMESTAMP,index);
#else
  (void)index;
#endif
 };
 if(f.autoExposure||f.exposure.image)run(4,1,1);
 mark(1);
 run(0,w,h);
 mark(2);
 run(varying?1:5,w,h);
 mark(3);
 int pass=varying?2:6;
 if(f.kernel==K::Quality&&!varying&&std::max(pc.time[2],pc.time[3])<.64f)
  pass=Pipelines::echoBase+Pipelines::presetCount-1;
 else if(echo)pass=Pipelines::echoBase+2*(unsigned(f.kernel)-unsigned(K::Echo))+int(varying);
 else if(guard)pass=varying?8:9;
 else if(!varying&&d.hdr&&f.kernel==K::Fast&&f.automatic==Reactive::Off)pass=7;
 else if(!varying&&f.kernel!=K::Reference&&f.automatic==Reactive::Off&&!f.reactive.image&&!f.composition.image){
  // HDR reuses the full Pair shader. For LDR keep only the external
  // mask branches, avoiding the Arc cost of the full composition path.
  int base=d.hdr?6:10;
#ifdef PL_DX12_AUDIT
  if(c->diagnostic==0)base=6;        // full, including Ref6 for Auto
  if(c->diagnostic==1)base=12;       // exact 7.0 specialized bytecode
  if(c->diagnostic==2)base=10;       // external mask support only
#endif
  pass=base+int(f.kernel==K::Fast);
 }
 run(pass,d.width,d.height);
 if(f.sharpness>0)run(3,d.width,d.height);
 if(restoreCount)cmd->SetDescriptorHeaps(restoreCount,restore);
 return S_OK;
}
}
