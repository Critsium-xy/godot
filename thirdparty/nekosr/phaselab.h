#pragma once
#ifdef USE_VOLK
#include <volk.h>
#else
#include <vulkan/vulkan.h>
#endif
#include <stdint.h>

// Vulkan 1.2, one ordered compute-capable queue per context. No implicit submits.
namespace phaselab {
enum class Reactive : uint32_t { Off=0, Mask=1, Layers=2, Guard=3 };
enum class Mode : uint32_t { Direct=0, Short=1, Eco=2, Track=3, Pair=4, Fit=5 };
enum class Encoding : uint32_t { Ldr8=0, Compact8=1, Hdr9e5=2 };
enum class Depth : uint32_t { Linear=1, Device=0, Reversed=2 };
struct CreateInfo {
    VkPhysicalDevice physical{};
    VkDevice device{};
    VkExtent2D maxInput{}, output{};
    Mode mode=Mode::Pair;
    Encoding encoding=Encoding::Ldr8;
    uint32_t framesInFlight=2;
    uint32_t history=6; // 2..8 slots. Eco also supports a 6-frame allocation.
    bool allowSharpening=false; // Reserve an immutable 8-byte/output-pixel scratch area.
};
struct View {
    VkImageView view{};
    VkImageLayout layout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
};
struct Dispatch {
    VkCommandBuffer cmd{};
    // Reuse a slot only after the GPU has finished the last dispatch in that slot.
    uint32_t slot{};
    VkExtent2D render{};
    View color{}, depth{}, motion{}, reactive{};
    VkImageView output{}; // RGBA16F storage, GENERAL. Input views are sampled at mip 0.
    float jitterX=0, jitterY=0; // projection offset in input pixels, same sign as FSR2
    float motionScaleX=1, motionScaleY=1; // vector * scale = previous minus current, input pixels
    bool jitteredMotion=false, reset=false;
    Depth depthMode=Depth::Device;
    float nearPlane=.1f,farPlane=250.f; // 0 far plane means infinite
    float preExposure=1; // positive scene-linear HDR only. Unchanged exposure on output.
    float reactiveGain=1;
    VkQueryPool timestamps{}; // Optional. Caller resets two timestamp queries before recording.
    uint32_t firstQuery=0;
    bool dualLayer=true,staticCache=true,adaptiveWindow=true;
    View composition{}; // Independent transparency/composition hint, R in [0,1].
    float sharpness=0; // Output-only. Range [0,1]. Zero bypasses the extra pass.
    View opaqueOnly{},exposure{};
    Reactive automatic=Reactive::Off;
    bool autoExposure=false;
    bool orthogonal=false,coverage=false,sceneReactive=false;
    float cameraScale=0; // Positive when exposure contains Godot adapted luminance.
    float frameTimeMs=16.667f,halfLifeMs=250.f;
    float autoTcThreshold=.05f,autoTcScale=1.f,autoReactiveScale=.9f,autoReactiveMax=.95f;
    // Optional transfer destination for the 4-byte internal exposure (test tooling).
    VkBuffer exposureResult{};
    bool displayMotion=false; // Motion texture and post-scale units both use output resolution.
 // Pair only. Reference keeps the generic 6.9 shader. Fast uses shorter split tracks.
 enum class Kernel : unsigned { Auto, Reference, Fast, Echo, Pulse, Quality };
 Kernel kernel=Kernel::Auto;
 float stability=0.5f; // Echo, Pulse and Quality, [0,1].
};
struct Context;
VkResult create(const CreateInfo&,Context**) noexcept;
// Caller owns layouts and external image barriers. Record once in frame order and submit in order.
VkResult dispatch(Context*,const Dispatch&,bool validateOnly=false) noexcept;
VkDeviceSize allocatedBytes(const Context*) noexcept;
// Caller must retire all referencing command buffers before destroying the context.
bool builtPipelines(const Context*) noexcept;
void destroy(Context*) noexcept;
}
