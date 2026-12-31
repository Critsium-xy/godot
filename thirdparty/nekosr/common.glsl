// Shared by all three Vulkan compute passes. Coordinates at pixel centers.
layout(local_size_x=8,local_size_y=8) in;
layout(push_constant) uniform Config {
    ivec4 extents;   // output, input
    ivec4 meta;      // sequence, capacity, maximum input area, preset
    vec4 optics;     // near, near / far, pre-exposure, reactive gain
    vec4 motion;     // input scale, compensation for baked projection jitter
    vec4 response;   // composition threshold, scale, reactive scale and cap
    vec4 timeParams; // frame time, metering half-life or camera scale, input/output ratio
    ivec4 flags;     // input flags, number of prior frames, variable sizes, reserved
} pc;
#define dim pc.extents.xy
#define low pc.extents.zw
#define frame pc.flags.y
#define depthCount pc.meta.y
layout(std430,binding=0) buffer Records {uvec2 records[];};
layout(std430,binding=1) buffer Vectors {uint velocity[];};
layout(std430,binding=2) buffer Stationary {uvec2 still[];};
layout(std430,binding=3) buffer Lighting {uint jobs[];};
layout(std430,binding=4) readonly buffer Positions {vec4 positions[8];int baseOffset[8];};
layout(constant_id=0) const bool variableSize=false;
layout(constant_id=1) const int path=0;
layout(binding=11) uniform sampler2D opaqueMap;
layout(binding=12) uniform sampler2D exposureMap;
float internalExposure(){
    if((pc.flags.x&1536)==0)return 1.;
    uint a=jobs[0];
    // Keep full precision on the adaptation feedback. Discard only the
    // low mantissa bits for local contrast classification.
    return uintBitsToFloat((pc.flags.x&512)!=0?((a+1024u)&0xfffff800u):a);
}
layout(binding=10) uniform sampler2D composition;
layout(binding=5) uniform sampler2D inColor;
layout(binding=6) uniform sampler2D inDepth;
layout(binding=7) uniform sampler2D inMotion;
layout(binding=8) uniform sampler2D reactive;
layout(rgba16f,binding=9) uniform writeonly image2D colorOut;
ivec2 extentAt(int k){return !variableSize?low:ivec2(positions[k].zw);}
vec2 scaleAt(int k){return !variableSize?vec2(1.):positions[k].zw/vec2(low);}
vec2 locate(vec2 p,int k){return variableSize?(p+.5)*scaleAt(k)-.5-positions[k].xy:p-positions[k].xy;}
bool validAt(ivec2 x,int k){return all(greaterThanEqual(x,ivec2(0)))&&all(lessThan(x,extentAt(k)));}
bool inside(ivec2 x){return all(greaterThanEqual(x,ivec2(0)))&&all(lessThan(x,low));}
int tiled2D(ivec2 q,int width){
    int tilesX=(width+3)>>2;
    int tile=(q.y>>2)*tilesX+(q.x>>2);
    int sub=((q.y&2)<<2)|((q.x&2)<<1)|((q.y&1)<<1)|(q.x&1);
    return (tile<<4)|sub;
}
int tiledArea(ivec2 d){
    return ((d.x+3)>>2)*((d.y+3)>>2)*16;
}
int indexOf(ivec2 p,int k){
    ivec2 d=extentAt(k),q=clamp(p,ivec2(0),d-1);
    return baseOffset[k]+tiled2D(q,d.x);
}
#if HDR
// Positive linear radiance in RGB9E5, independent of per-frame pre-exposure.
uint encode(vec3 c){
    c=clamp(c,0.,65408.);
    float hi=max(max(c.x,c.y),c.z);
    uint e=uint(clamp(int(floatBitsToUint(hi)>>23u)-111,0,31));
    if(roundEven(hi*uintBitsToFloat((151u-e)<<23u))>511.&&e<31u)++e;
    uvec3 v=uvec3(min(vec3(511.),roundEven(c*uintBitsToFloat((151u-e)<<23u))));
    return (e<<27u)|(v.z<<18u)|(v.y<<9u)|v.x;
}
vec3 rgb(uint a){return vec3(uvec3(a,a>>9u,a>>18u)&511u)*uintBitsToFloat(((a>>27u)+103u)<<23u);}
#else
uint encode(vec3 c){return packUnorm4x8(vec4(c,0.));}
vec3 rgb(uint a){return unpackUnorm4x8(a&0xffffffu).rgb;}
#endif
float lumin(vec3 v){
#if HDR
    precise float y=((.2126*v.r+.7152*v.g)+.0722*v.b)*internalExposure();
    return y/(1.+y);
#else
    return dot(v,vec3(.2126,.7152,.0722));
#endif
}
int scratchStart(){
    ivec2 counts=(low+7)/8;
    return 1+counts.x*counts.y+(path==5?tiledArea(low):0);
}
int fitIndex(int i){
    ivec2 counts=(low+7)/8;
    return 1+counts.x*counts.y+(i-baseOffset[0]);
}
float unpackZ(uint a){
#if COMPACT
    return uintBitsToFloat(a&0xffff0000u);
#else
    // Transparent views store 8-bit coverage in the low depth mantissa.
    return uintBitsToFloat((pc.flags.x&16384)!=0?a&0xffffff00u:a);
#endif
}
vec2 flowAt(int i){
#if COMPACT
    uvec2 a=records[i];
    uint f=((a.x>>24u)<<16u)|(a.y&65535u);
    return unpackHalf2x16(((f&4095u)<<4u)|((f>>12u)<<20u));
#else
    return unpackHalf2x16(velocity[i]);
#endif
}
