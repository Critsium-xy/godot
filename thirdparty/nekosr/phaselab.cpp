#include "phaselab.h"
#include <cmath>
#include <new>
#include <memory>
#include <array>
#include <algorithm>
#include <cstring>
namespace phaselab {
namespace {
#include "shaders.inl"
struct Buffer {VkBuffer handle{};VkDeviceMemory memory{};VkDeviceSize size{};};
struct Push {int extents[4],meta[4]; float optics[4],motion[4],response[4],timeParams[4]; int flags[4];};
static_assert(sizeof(Push)==112);
struct Position {float x,y,w,h;};
static void check(VkResult r){if(r!=VK_SUCCESS)throw r;}
static void sync(VkCommandBuffer cb,VkPipelineStageFlags from,VkPipelineStageFlags to,VkAccessFlags src,VkAccessFlags dst){
    VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    b.srcAccessMask=src;b.dstAccessMask=dst;
    vkCmdPipelineBarrier(cb,from,to,0,1,&b,0,nullptr,0,nullptr);
}
}
// One render thread can service multiple viewports. A weak cache shares only
// immutable pipelines and cannot keep a retired device alive.
struct Pipelines {
    CreateInfo key{};
    static constexpr unsigned echoBase=11,qualityLow=echoBase+6,count=qualityLow+1;
    VkPipeline pipeline[count]{};
    ~Pipelines(){for(auto handle:pipeline)if(handle)vkDestroyPipeline(key.device,handle,nullptr);}
};
struct Context {
    CreateInfo desc{};
    Position past[8]{};
    int sequence=0,count=0,kind=-1;
    Buffer buffers[5]{};
    VkDescriptorSetLayout bindings{};
    VkPipelineLayout layout{};
    VkDescriptorPool pool{};
    VkDescriptorSet sets[16]{};
    std::shared_ptr<Pipelines> shared;
    bool built=false;
    VkSampler sampler{};
    VkDeviceSize total=0;
};
void destroy(Context* c) noexcept {
    if(!c)return;
    auto d=c->desc.device;
    c->shared.reset();
    vkDestroyPipelineLayout(d,c->layout,nullptr);
    vkDestroyDescriptorPool(d,c->pool,nullptr);
    vkDestroyDescriptorSetLayout(d,c->bindings,nullptr);
    vkDestroySampler(d,c->sampler,nullptr);
    for(auto& b:c->buffers){
        vkDestroyBuffer(d,b.handle,nullptr);
        vkFreeMemory(d,b.memory,nullptr);
    }
    delete c;
}
bool builtPipelines(const Context* c) noexcept{return c&&c->built;}
VkDeviceSize allocatedBytes(const Context* c) noexcept{return c?c->total:0;}
VkResult create(const CreateInfo& in,Context** result) noexcept{
    if(!result)return VK_ERROR_INITIALIZATION_FAILED;
    *result=nullptr;
    auto d=in.device;auto m=in.maxInput;auto o=in.output;
    if(!d||!in.physical||!m.width||!m.height||m.width>o.width||m.height>o.height||
       !in.framesInFlight||in.framesInFlight>16||in.history<2||in.history>8||unsigned(in.mode)>5||unsigned(in.encoding)>2)
        return VK_ERROR_INITIALIZATION_FAILED;
    Context* c=new(std::nothrow) Context{};
    if(!c)return VK_ERROR_OUT_OF_HOST_MEMORY;
    c->desc=in;
    try{
        VkPhysicalDeviceProperties props{};vkGetPhysicalDeviceProperties(in.physical,&props);
        auto& lim=props.limits;
        if(lim.maxPerStageDescriptorStorageBuffers<5||o.width>lim.maxImageDimension2D||o.height>lim.maxImageDimension2D)
            throw VK_ERROR_FEATURE_NOT_PRESENT;
        VkPhysicalDeviceMemoryProperties mem{};vkGetPhysicalDeviceMemoryProperties(in.physical,&mem);
        VkDeviceSize inSlice=VkDeviceSize((m.width+3u)&~3u)*((m.height+3u)&~3u);
        VkDeviceSize outPad=VkDeviceSize((o.width+3u)&~3u)*((o.height+3u)&~3u);
        VkDeviceSize n=inSlice*in.history;
        VkDeviceSize sizes[]={n*8,in.encoding==Encoding::Compact8?4:n*4,outPad*16,
            4+VkDeviceSize((m.width+7)/8)*((m.height+7)/8)*4+(in.mode==Mode::Fit?inSlice*4:0)+(in.allowSharpening?outPad*8:0),sizeof(c->past)+8*sizeof(int)};
        for(int i=0;i<5;i++){
            auto& b=c->buffers[i];b.size=sizes[i];if(b.size>lim.maxStorageBufferRange)throw VK_ERROR_FEATURE_NOT_PRESENT;
            VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            bi.size=b.size;bi.usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT|(i==3?VK_BUFFER_USAGE_TRANSFER_SRC_BIT:0);
            check(vkCreateBuffer(d,&bi,nullptr,&b.handle));
            VkMemoryRequirements req{};vkGetBufferMemoryRequirements(d,b.handle,&req);
            VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            alloc.allocationSize=req.size;
            uint32_t t=0;for(;t<mem.memoryTypeCount;t++)if((req.memoryTypeBits&(1u<<t))&&(mem.memoryTypes[t].propertyFlags&VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))break;
            if(t==mem.memoryTypeCount)throw VK_ERROR_FEATURE_NOT_PRESENT;
            alloc.memoryTypeIndex=t;check(vkAllocateMemory(d,&alloc,nullptr,&b.memory));
            check(vkBindBufferMemory(d,b.handle,b.memory,0));c->total+=req.size;
        }
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.addressModeU=si.addressModeV=si.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        check(vkCreateSampler(d,&si,nullptr,&c->sampler));
        VkDescriptorSetLayoutBinding bindings[13]{};
        for(uint32_t i=0;i<13;i++)bindings[i]={i,i<5?VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:i!=9?VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
        VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};li.bindingCount=13;li.pBindings=bindings;
        check(vkCreateDescriptorSetLayout(d,&li,nullptr,&c->bindings));
        VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(Push)};
        VkPipelineLayoutCreateInfo pi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pi.setLayoutCount=1;pi.pSetLayouts=&c->bindings;pi.pushConstantRangeCount=1;pi.pPushConstantRanges=&range;
        check(vkCreatePipelineLayout(d,&pi,nullptr,&c->layout));
        uint32_t num=in.framesInFlight;
        VkDescriptorPoolSize ps[]={{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,num*5},{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,num*7},{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,num}};
        VkDescriptorPoolCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};di.maxSets=num;di.poolSizeCount=3;di.pPoolSizes=ps;
        check(vkCreateDescriptorPool(d,&di,nullptr,&c->pool));
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool=c->pool;ai.descriptorSetCount=1;ai.pSetLayouts=&c->bindings;
        for(uint32_t j=0;j<num;j++){
            check(vkAllocateDescriptorSets(d,&ai,&c->sets[j]));
            VkDescriptorBufferInfo buf[5]{};VkWriteDescriptorSet writes[5]{};
            for(uint32_t k=0;k<5;k++){
                buf[k]={c->buffers[k].handle,0,c->buffers[k].size};
                auto& w=writes[k];w.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                w.dstSet=c->sets[j];w.dstBinding=k;w.descriptorCount=1;
                w.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;w.pBufferInfo=&buf[k];
            }
            vkUpdateDescriptorSets(d,5,writes,0,nullptr);
        }
        static thread_local std::weak_ptr<Pipelines> cache;
        if(auto shared=cache.lock()){
            const auto& key=shared->key;
            if(key.device==d&&key.mode==in.mode&&key.encoding==in.encoding&&key.allowSharpening==in.allowSharpening){
                c->shared=shared;
                *result=c;return VK_SUCCESS;
            }
        }
        c->shared=std::make_shared<Pipelines>();
        c->shared->key=in;
        struct Shader {const uint32_t* words; size_t bytes;};
        #define PL_SHADER(name) {name,sizeof(name)}
        const Shader stages[][3]={
            {PL_SHADER(input0),PL_SHADER(input1),PL_SHADER(input2)},
            {PL_SHADER(light0),PL_SHADER(light1),PL_SHADER(light2)},
            {PL_SHADER(resolve0),PL_SHADER(resolve1),PL_SHADER(resolve2)},
            {PL_SHADER(sharpen0),PL_SHADER(sharpen1),PL_SHADER(sharpen2)},
            {PL_SHADER(plain0),PL_SHADER(plain1),PL_SHADER(plain2)},
            {PL_SHADER(fast0),PL_SHADER(fast1),PL_SHADER(fast2)},
            {PL_SHADER(guard0),PL_SHADER(guard1),PL_SHADER(guard2)},
        };
        const unsigned e=unsigned(in.encoding);
        struct Pass {Shader shader; bool variable;};
        // Fixed and mixed-extent kernels use the same module with different specialization constants.
        const Pass passes[]={
            {stages[0][e],false},{stages[1][e],false},{stages[2][e],false},
            {stages[1][e],true},{stages[2][e],true},{stages[3][e],true},{PL_SHADER(meter0),true},
            {stages[4][e],false},{stages[5][e],false},{stages[6][e],false},{stages[6][e],true},
            {PL_SHADER(echo2),false},{PL_SHADER(echo2),true},{PL_SHADER(pulse2),false},{PL_SHADER(pulse2),true},
            {PL_SHADER(quality2),false},{PL_SHADER(quality2),true},{PL_SHADER(qualityLow2),false},
        };
        #undef PL_SHADER
        static_assert(sizeof(passes)/sizeof(Pass)==Pipelines::count);
        unsigned pipelineCount=in.mode!=Mode::Pair?7:in.encoding==Encoding::Hdr9e5?Pipelines::count:Pipelines::echoBase;
        for(unsigned i=0;i<pipelineCount;i++){
            if(i==5&&!in.allowSharpening)continue;
            VkShaderModuleCreateInfo sc{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            sc.codeSize=passes[i].shader.bytes;sc.pCode=passes[i].shader.words;
            VkShaderModule module{};check(vkCreateShaderModule(d,&sc,nullptr,&module));
            VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};ci.layout=c->layout;
            ci.stage.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            ci.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT;ci.stage.module=module;ci.stage.pName="main";
            VkSpecializationMapEntry keys[]={{0,0,4},{1,4,4}};
            uint32_t args[]={uint32_t(passes[i].variable),in.mode>=Mode::Track?unsigned(in.mode):0u};
            VkSpecializationInfo spec{2,keys,sizeof(args),args};ci.stage.pSpecializationInfo=&spec;
            VkResult r=vkCreateComputePipelines(d,VK_NULL_HANDLE,1,&ci,nullptr,&c->shared->pipeline[i]);
            vkDestroyShaderModule(d,module,nullptr);check(r);
        }
        cache=c->shared;c->built=true;
        *result=c;return VK_SUCCESS;
    }catch(VkResult e){destroy(c);return e;}
    catch(...){destroy(c);return VK_ERROR_INITIALIZATION_FAILED;}
}
VkResult dispatch(Context* c,const Dispatch& f,bool validateOnly) noexcept{
    if(!c)return VK_ERROR_INITIALIZATION_FAILED;
    auto& d=c->desc;auto m=d.maxInput;auto o=d.output;auto r=f.render;auto cmd=f.cmd;
    auto valid=[](View v){return v.view&&(v.layout==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL||v.layout==VK_IMAGE_LAYOUT_GENERAL||v.layout==VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);};
    if((!validateOnly&&!cmd)||!r.width||!r.height||r.width>m.width||r.height>m.height||f.slot>=d.framesInFlight||
       !valid(f.color)||!valid(f.motion)||!valid(f.depth)||!f.output||(f.reactive.view&&!valid(f.reactive))||
       (f.composition.view&&(!valid(f.composition)||f.output==f.composition.view))||
       f.output==f.color.view||f.output==f.depth.view||f.output==f.motion.view||f.output==f.reactive.view||
       !(f.nearPlane>0)||!(f.farPlane==0||f.farPlane>f.nearPlane)||unsigned(f.depthMode)>2||
       !(f.preExposure>0)||(d.encoding!=Encoding::Hdr9e5&&f.preExposure!=1.f)||f.reactiveGain<0)
        return VK_ERROR_INITIALIZATION_FAILED;
    for(auto v:{f.nearPlane,f.farPlane,f.jitterX,f.jitterY,f.motionScaleX,f.motionScaleY,f.preExposure,f.reactiveGain})
        if(!std::isfinite(v))return VK_ERROR_INITIALIZATION_FAILED;
    if(!(f.sharpness>=0&&f.sharpness<=1))return VK_ERROR_INITIALIZATION_FAILED;
    if(f.sharpness>0&&!d.allowSharpening)return VK_ERROR_FEATURE_NOT_PRESENT;
    using K=Dispatch::Kernel;
    bool guard=f.automatic==Reactive::Guard;
    bool echo=f.kernel>=K::Echo&&f.kernel<=K::Quality;
    if(echo&&(d.encoding!=Encoding::Hdr9e5||d.history!=8||f.reactive.view||f.automatic!=Reactive::Off||
              !(f.stability>=0&&f.stability<=1)))return VK_ERROR_INITIALIZATION_FAILED;
    if(unsigned(f.kernel)>unsigned(K::Quality)||((guard||f.kernel!=K::Auto)&&d.mode!=Mode::Pair)||
       (guard&&f.kernel!=K::Auto)||(f.kernel==K::Fast&&f.automatic!=Reactive::Off))return VK_ERROR_INITIALIZATION_FAILED;
    if(unsigned(f.automatic)>3||f.autoExposure&&f.exposure.view||
       (f.exposure.view&&(!valid(f.exposure)||f.exposure.view==f.output))||
       (!guard&&f.automatic!=Reactive::Off&&(!valid(f.opaqueOnly)||f.opaqueOnly.view==f.output))||
       (f.exposureResult&&!f.autoExposure&&!f.exposure.view))return VK_ERROR_INITIALIZATION_FAILED;
    for(auto x:{f.frameTimeMs,f.halfLifeMs,f.autoTcThreshold,f.autoTcScale,f.autoReactiveScale,f.autoReactiveMax})
        if(!std::isfinite(x)||x<0)return VK_ERROR_INITIALIZATION_FAILED;
    if(f.autoReactiveMax>1)return VK_ERROR_INITIALIZATION_FAILED;
    if(!std::isfinite(f.cameraScale)||f.cameraScale<0)return VK_ERROR_INITIALIZATION_FAILED;
    if(validateOnly)return VK_SUCCESS;
    auto set=c->sets[f.slot];
    View views[]={f.color,f.depth,f.motion,f.reactive.view?f.reactive:f.color,{f.output,VK_IMAGE_LAYOUT_GENERAL},f.composition.view?f.composition:f.color,(guard||f.automatic==Reactive::Off)?f.color:f.opaqueOnly,f.exposure.view?f.exposure:f.color};
    VkDescriptorImageInfo images[8]{};VkWriteDescriptorSet writes[8]{};
    for(uint32_t j=0;j<8;j++){
        images[j]={j==4?VK_NULL_HANDLE:c->sampler,views[j].view,views[j].layout};
        auto& w=writes[j];w.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;w.dstSet=set;w.dstBinding=5+j;
        w.descriptorCount=1;w.descriptorType=j==4?VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;w.pImageInfo=&images[j];
    }
    vkUpdateDescriptorSets(d.device,8,writes,0,nullptr);
    const auto compute=VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    const auto transfer=VK_PIPELINE_STAGE_TRANSFER_BIT;
    const auto rw=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
    sync(cmd,compute|transfer,compute|transfer,rw|VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_TRANSFER_READ_BIT,rw|VK_ACCESS_TRANSFER_WRITE_BIT);
    int kind=(echo?16:0)|(guard?8:0)|int(f.automatic==Reactive::Layers)|(f.autoExposure?2:f.exposure.view?4:0);
    if(c->kind!=kind||f.reset||!c->sequence||c->sequence>=0x3ffffffe){
        c->sequence=0;c->count=0;c->kind=kind;
        vkCmdFillBuffer(cmd,c->buffers[2].handle,0,VK_WHOLE_SIZE,0);
    }
    const auto prev=c->past[0];
    float jx=0,jy=0;
    if(f.jitteredMotion&&c->count){
        jx=f.jitterX+prev.x*r.width/prev.w;jy=f.jitterY+prev.y*r.height/prev.h;
    }
    // Save the outgoing phase before shifting the position history.
    const auto outgoing=c->past[7];
    bool repeatPhase=echo&&c->sequence>=8&&outgoing.w==r.width&&outgoing.h==r.height&&
            std::abs(outgoing.x+f.jitterX)<1.e-5f&&std::abs(outgoing.y+f.jitterY)<1.e-5f;
    for(int i=7;i>0;i--)c->past[i]=c->past[i-1];
    c->past[0]={-f.jitterX,-f.jitterY,float(r.width),float(r.height)};
    int varying=0;
    for(int k=1;k<=c->count;k++)if(c->past[k].w!=r.width||c->past[k].h!=r.height)varying=1;
    int inSliceInt=int(((m.width+3u)&~3u)*((m.height+3u)&~3u));
    Push pc={{int(o.width),int(o.height),int(r.width),int(r.height)},
        {++c->sequence,int(d.history),inSliceInt,int(d.mode)},
        {f.nearPlane,f.farPlane?f.nearPlane/f.farPlane:0.f,f.preExposure,f.reactiveGain},
        {f.motionScaleX*(f.displayMotion?float(r.width)/o.width:1.f),
         f.motionScaleY*(f.displayMotion?float(r.height)/o.height:1.f),jx,jy},
        {f.autoTcThreshold,f.autoTcScale,f.autoReactiveScale,f.autoReactiveMax},{f.frameTimeMs,f.cameraScale>0?f.cameraScale:f.halfLifeMs,float(r.width)/o.width,float(r.height)/o.height},
        {int(f.depthMode)|(f.reactive.view?8:0)|(f.dualLayer?0:16)|(f.staticCache?0:32)|(f.adaptiveWindow?0:64)|(f.displayMotion?128:0)|(f.composition.view?256:0)|(f.autoExposure?512:0)|(f.exposure.view?1024:0)|(f.automatic==Reactive::Mask?2048:f.automatic==Reactive::Layers?4096:0),c->count,varying,0}};
    if(echo)pc.response[0]=f.stability;
    if(repeatPhase)pc.flags[0]|=131072;
    pc.flags[0]|=(f.orthogonal?8192:0)|(f.coverage?16384:0)|(f.sceneReactive?32768:0)|(f.cameraScale>0?65536:0);
    if(f.sharpness>0)std::memcpy(&pc.flags[3],&f.sharpness,4);
    c->count=std::min(c->count+1,int(d.history)-1);
    struct Block { Position past[8]; int baseOffset[8]; } block{};
    std::memcpy(block.past,c->past,sizeof(c->past));
    for(int k=0;k<=pc.flags[1];k++)block.baseOffset[k]=((c->sequence-k)%pc.meta[1])*pc.meta[2];
    vkCmdUpdateBuffer(cmd,c->buffers[4].handle,0,sizeof(block),&block);
    sync(cmd,transfer,compute,VK_ACCESS_TRANSFER_WRITE_BIT,rw);
    vkCmdPushConstants(cmd,c->layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(pc),&pc);
    vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,c->layout,0,1,&set,0,nullptr);
    if(f.autoExposure||f.exposure.view){
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,c->shared->pipeline[6]);
        vkCmdDispatch(cmd,1,1,1);
        sync(cmd,compute,compute,VK_ACCESS_SHADER_WRITE_BIT,rw);
        if(f.exposureResult){
            sync(cmd,compute,transfer,VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT);
            VkBufferCopy read{0,0,4};
            vkCmdCopyBuffer(cmd,c->buffers[3].handle,f.exposureResult,1,&read);
        }
    }
    for(int i=0;i<3;i++){
        auto extent=i==2?o:r;
        int pass=i+(varying&&i>0?2:0);
        if(i==2&&f.kernel==K::Quality&&!varying&&std::max(pc.timeParams[2],pc.timeParams[3])<.64f)
            pass=Pipelines::qualityLow;
        else if(i==2&&echo)pass=Pipelines::echoBase+2*(unsigned(f.kernel)-unsigned(K::Echo))+varying;
        else if(i==2&&guard)pass=9+varying;
        else if(i==2&&!varying&&d.mode==Mode::Pair&&f.kernel==K::Fast&&f.automatic==Reactive::Off)pass=8;
        else if(i==2&&!varying&&d.mode==Mode::Pair&&f.kernel!=K::Reference&&
                f.automatic==Reactive::Off&&!f.reactive.view&&!f.composition.view)pass=7;
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,c->shared->pipeline[pass]);
        vkCmdDispatch(cmd,(extent.width+7)/8,(extent.height+7)/8,1);
        if(i!=2&&f.timestamps)vkCmdWriteTimestamp(cmd,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,f.timestamps,f.firstQuery+i);
        if(i!=2)sync(cmd,compute,compute,VK_ACCESS_SHADER_WRITE_BIT,rw);
    }
    if(f.sharpness>0){
        sync(cmd,compute,compute,VK_ACCESS_SHADER_WRITE_BIT,rw);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,c->shared->pipeline[5]);
        vkCmdDispatch(cmd,(o.width+7)/8,(o.height+7)/8,1);
    }
    return VK_SUCCESS;
}
}
