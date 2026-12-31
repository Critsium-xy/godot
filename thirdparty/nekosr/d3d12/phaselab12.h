#pragma once
#include <d3d12.h>
#include <cstdint>
namespace phaselab12 {
struct Context;
struct Config {
 ID3D12Device* device{};
 unsigned maxWidth{},maxHeight{},width{},height{};
 bool hdr=true,allowSharpening=false;
 unsigned history=6,framesInFlight=3;
};
struct Texture { ID3D12Resource* image{}; DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN; };
enum class Reactive:unsigned {Off,Mask,Layers, Guard=3};
struct Frame {
 ID3D12GraphicsCommandList* cmd{};
 unsigned slot{},width{},height{};
 Texture color{},depth{},motion{},reactive{},composition{},opaque{},exposure{};
 ID3D12Resource* output{};
 float jitterX=0,jitterY=0,scaleX=1,scaleY=1,nearZ=.1f,farZ=250,preExposure=1,sharpness=0;
 bool linearZ=false,reversedZ=false,reset=false,displayMotion=false,jitteredMotion=false,autoExposure=false;
 Reactive automatic=Reactive::Off;
 bool orthogonal=false,coverage=false,sceneReactive=false,adaptiveWindow=true;
    float cameraScale=0; // Positive when exposure contains Godot adapted luminance.
    float frameTimeMs=16.667f,halfLifeMs=250,threshold=.05f,tcScale=1,reactScale=.9f,reactMax=.95f;
 // Pair only. Reference keeps the generic 6.9 shader. Fast uses shorter split tracks.
 enum class Kernel : unsigned { Auto, Reference, Fast, Echo, Pulse, Quality };
 Kernel kernel=Kernel::Auto;
 float stability=0.5f; // Echo, Pulse and Quality, [0,1].
 float reactiveGain=1;
 // Optional host heaps to rebind on return. Host still rebinds root tables, signature and PSO.
 ID3D12DescriptorHeap* restoreResources=nullptr;
 ID3D12DescriptorHeap* restoreSamplers=nullptr;
};
HRESULT create(const Config&,Context**) noexcept;
HRESULT dispatch(Context*,const Frame&,bool validateOnly=false) noexcept;
uint64_t allocatedBytes(const Context*) noexcept;
bool builtPipelines(const Context*) noexcept;
void destroy(Context*) noexcept;
}
