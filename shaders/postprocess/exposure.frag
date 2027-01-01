#version 450
#include "common/scene.glsl"
#include "common/draw.glsl"
#include "common/optical_math.glsl"
layout(set=0,binding=4) uniform sampler2D hdrImage;
layout(set=0,binding=10) uniform sampler2D previous;
layout(location=0) out vec4 meter;

void main() {
    // Stratified through the central field. Sky radiance is composed at
    // Tone, so zero-coverage rays must not be mistaken for a black wall.
    vec2 sum=vec2(0.);
    for(int i=0;i<192;++i) {
        vec2 uv=(vec2(i%16,i/16)+.5)/vec2(16.,12.);
        vec4 pixel=textureLod(hdrImage,uv,0.);
        vec2 r=uv-.5;
        float w=exp2(-8.*dot(r,r))*float(pixel.a>0.);
        float y=dot(pixel.rgb,vec3(.2126,.7152,.0722))*scene.settings.x;
        sum+=w*vec2(log2(clamp(y,.004,3.)),1.);
    }
    float day=smoothstep(-.16,.12,dot(scene.lightDirection.xyz,scene.sky.xyz));
    float target=sum.y>0. ? exposureTarget(sum.x/sum.y,day,scene.adaptation.x,scene.adaptation.y) : 0.;
    float ev=target;
    if(drawData.baseMetal.w>0. && scene.lens.w>=0.) {
        float old=texelFetch(previous,ivec2(0),0).r;
        ev=exposureStep(old,target,scene.lens.w,scene.adaptation.z,scene.adaptation.w);
    }
    meter=vec4(ev,target,sum);
}
