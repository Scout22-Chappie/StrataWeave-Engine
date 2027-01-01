#version 450
#include "common/scene.glsl"
#include "common/draw.glsl"
#ifndef SW_CORE_ONLY
#include "lighting/atmosphere.glsl"
#endif
#include "common/scatter.glsl"
layout(set=0,binding=10) uniform sampler2D source;
layout(set=0,binding=11) uniform sampler2D detail;
layout(location=0) out vec4 filtered;

vec4 prefilter() {
    ivec2 limit=textureSize(source,0)-1;
    ivec2 p=ivec2(gl_FragCoord.xy)*2;
    vec4 sum=vec4(0.);
    float weights=0.;
    for (int i=0; i<4; ++i) {
        vec3 c=sourceRadiance(source,min(p+ivec2(i&1,i>>1),limit));
        vec3 energy=luminous(c);
        float w=karisWeight(energy);
        float gate=smoothstep(2.5,7.,max(energy.x,max(energy.y,energy.z)));
        sum+=w*vec4(energy,gate*dot(energy,rec709));
        weights+=w;
    }
    return sum/weights;
}
vec4 tent(vec2 uv,vec2 pitch) {
    // Four bilinear footprints integrate the separable 1:2:1 tent.
    vec2 d=.5*pitch;
    return .25*(textureLod(source,uv+d,0.)+textureLod(source,uv-d,0.)
               +textureLod(source,uv+d*vec2(-1,1),0.)+textureLod(source,uv+d*vec2(1,-1),0.));
}
vec3 streakInput(vec4 v) {
    // Redistribute only the high-energy fraction measured before blurring.
    return v.rgb*(v.a/max(dot(rec709,v.rgb),1.e-6));
}
void main() {
    int stage=int(drawData.baseMetal.z);
    if (stage==2) {
        filtered=prefilter();
        return;
    }
    vec2 uv=gl_FragCoord.xy*drawData.baseMetal.xy;
    vec2 pitch=1./vec2(textureSize(source,0));
    if (stage<=6) {
        filtered=tent(uv,pitch);
        return;
    }
    vec4 wide=tent(uv,pitch);
    vec4 local=texelFetch(detail,ivec2(gl_FragCoord.xy),0);
    if (stage==8 && scene.scatter.y>0.) {
        vec2 dx=vec2(drawData.baseMetal.x*1.75,0.);
        vec3 center=streakInput(local);
        vec3 line=center*glareWeight(0);
        for(int i=1;i<=4;++i) {
            vec2 offset=float(i)*dx;
            float w=glareWeight(i);
            line+=w*(streakInput(textureLod(detail,uv+offset,0.))
                    +streakInput(textureLod(detail,uv-offset,0.)));
        }
        local.rgb+=scene.scatter.y*vec3(.90,.98,1.)*(line-center);
    }
    filtered=mix(local,wide,.56);
}
