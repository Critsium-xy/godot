vec3 sceneAt(sampler2D tex,ivec2 coord){
    vec3 c=texelFetch(tex,clamp(coord,ivec2(0),low-1),0).rgb/pc.optics.z;
    return any(isnan(c))||any(isinf(c))?vec3(0):clamp(c,0.,65408.);
}
vec3 postAt(vec2 p){
    ivec2 b=ivec2(floor(p));vec2 t=fract(p);
    return mix(mix(sceneAt(inColor,b),sceneAt(inColor,b+ivec2(1,0)),t.x),
               mix(sceneAt(inColor,b+ivec2(0,1)),sceneAt(inColor,b+1),t.x),t.y);
}
vec3 opaqueAt(vec2 p){
    ivec2 b=ivec2(floor(p));vec2 t=fract(p);
    return mix(mix(sceneAt(opaqueMap,b),sceneAt(opaqueMap,b+ivec2(1,0)),t.x),
               mix(sceneAt(opaqueMap,b+ivec2(0,1)),sceneAt(opaqueMap,b+1),t.x),t.y);
}
float automaticWeight(vec3 before,vec3 after){
    float exposure=internalExposure();
    // Compare signed RGB differences before taking magnitudes so a
    // chromatic effect is still detected at constant luminance.
    vec3 a=before*exposure,b=after*exposure;
    vec3 r=abs(a-b)/(.12+max(a,b));
    float diff=max(max(r.r,r.g),r.b);
    float tc=clamp((diff-pc.response.x)*pc.response.y,0.,1.);
    return max(tc*tc,min(pc.response.w,diff*pc.response.z));
}
