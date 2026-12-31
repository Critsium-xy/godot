float kernel(vec2 r,vec2 fall){
    return exp2(-dot(r*r,fall))*(1.-smoothstep(.76,1.,max(abs(r.x),abs(r.y))));
}
// Godot stores forward transparency in scene alpha. Fetch it directly so
// both backends see the same channel without a swizzled alias or a copy.
float engineReactive(ivec2 u){
    if((pc.flags.x&32768)==0)return 0.;
    float a=texelFetch(inColor,clamp(u,ivec2(0),low-1),0).a;
    return isnan(a)?0.:clamp(a,0.,.9);
}

// Follow coverage in input pixel space. Limit history to the current
// footprint so a removed translucent object cannot leave opaque pixels.
float coverageAt(vec2 target,int center){
    vec2 pos=target;
    vec2 v=flowAt(center);
    float minA=1.,maxA=0.,current=0.,sum=0.,weight=0.;
    for(int k=0;k<min(4,min(depthCount,frame+1));k++){
        vec2 q=locate(pos,k);
        ivec2 base=ivec2(floor(q));
        for(int t=0;t<4;t++){
            ivec2 x=base+ivec2(t&1,t>>1);
            float a=float(records[indexOf(x,k)].y&255u)/255.;
            vec2 r=abs(vec2(x)-q);
            if(k==0){
                current+=a*(1.-r.x)*(1.-r.y);
                minA=min(minA,a);maxA=max(maxA,a);
            }
            if(validAt(x,k)){
                float w=kernel(r,vec2(6.)/max(scaleAt(k)*scaleAt(k),vec2(.01)))/(1.+float(k));
                sum+=a*w;weight+=w;
            }
        }
        if(k==0&&maxA-minA<.002)return current;
        if(k>0)v=flowAt(indexOf(ivec2(floor(q+.5)),k))/scaleAt(k);
        pos+=v;
    }
    float a=clamp(sum/max(weight,.0001),minA,maxA);
    return mix(current,a,smoothstep(.01,.15,weight)*.8);
}

// Both resolve paths write the same tiled surface when sharpening is enabled.
void storeResolved(ivec2 id,int stillIdx,vec2 target,int center,vec3 color){
#if HDR
    color=clamp(color*pc.optics.z,0.,65504.);
#else
    color=clamp(color,0.,1.);
#endif
    float coverage=1.;
    if((pc.flags.x&16384)!=0){
        coverage=clamp(coverageAt(target,center),0.,1.);
        if(coverage<=0.)color=vec3(0.);
    }
    if(pc.flags.w!=0){
        if((pc.flags.x&16384)==0){
            jobs[scratchStart()+stillIdx]=encode(color);
        }else{
            int j=scratchStart()+2*stillIdx;
            jobs[j]=packHalf2x16(color.xy);
            jobs[j+1]=packHalf2x16(vec2(color.z,coverage));
        }
    }else imageStore(colorOut,id,vec4(color,coverage));
}
