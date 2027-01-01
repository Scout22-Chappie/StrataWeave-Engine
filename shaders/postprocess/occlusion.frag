#version 450
#include "common/scene.glsl"

layout(set = 0, binding = 6) uniform sampler2D depthImage;
layout(location = 0) out vec4 outOcclusion;
#include "postprocess/depth.glsl"

// Integrate the projected cosine analytically between the eye and
// each horizon. The two sides of a slice have opposite signed angles.
float arc(float h,float n) {
    return .25*(cos(n)+2.*h*sin(n)-cos(2.*h-n));
}
float gtao(Lens lens,ivec2 p,ivec2 limit,vec2 ray,float z,float pixel,vec3 normal,float jitter) {
    vec3 eye=lens.ortho ? vec3(0.,0.,-1.) : normalize(vec3(-ray,-1.));
    float angle=1.04719755*jitter;
    vec2 dir=vec2(cos(angle),sin(angle));
    const mat2 turn=mat2(.5,.8660254,-.8660254,.5);
    // Sample the near field densely, then search for a second horizon
    // at architectural scale. All distance falloffs use metric deltas.
    vec3 radii=clamp(vec3(.04,.17,.76)/pixel,vec3(1.5,3.,6.),vec3(8.,38.,128.));
    float freeArc=0.,visibleArc=0.;
    for (int i=0;i<3;++i) {
        vec3 tangent=normalize(vec3(dir,0.)-eye*dot(dir,eye.xy));
        vec2 projection=vec2(max(dot(normal,eye),0.),dot(normal,tangent));
        float weight=length(projection);
        float n=atan(projection.y,max(projection.x,1.e-6));
        for(int side=-1;side<=1;side+=2) {
            float end=n+float(side)*1.57079633;
            float floorCos=cos(end);
            float horizon=floorCos;
            float stride=.72+.56*fract(jitter*3.+float(2*i+side)*.381966);
            for(int r=0;r<3;++r) {
                ivec2 reach=ivec2(round(dir*(float(side)*stride*radii[r])));
                vec3 d=sampleDelta(lens,p,reach,ray,z,limit);
                float d2=max(dot(d,d),1.e-10);
                float cosine=(dot(d,eye)-(.00065+.16*pixel))*inversesqrt(d2);
                float near=1.-smoothstep(.0036,.09,d2);
                float far=1.-smoothstep(.16,3.24,d2);
                float fade=.32*near+.68*far;
                horizon=max(horizon,mix(floorCos,cosine,fade));
            }
            float h=float(side)*acos(clamp(horizon,-1.,1.));
            freeArc+=weight*arc(end,n);
            visibleArc+=weight*arc(h,n);
        }
        dir=turn*dir;
    }
    float blocked=1.-visibleArc/max(freeArc,1.e-6);
    return .84*clamp(blocked,0.,1.)*(1.-smoothstep(26.,45.,z));
}

float contact(Lens lens,ivec2 p,ivec2 limit,vec2 ray,float z,float pixel,vec3 normal,float jitter) {
    // Project the direction, not a world position. A clip-space direction
    // has w equal to its component along the forward camera axis.
    vec4 L=scene.viewProjection*vec4(scene.lightDirection.xyz,0.);
    vec2 size=vec2(limit+1);
    vec2 ndc=2.*(vec2(p)+.5)/size-1.;
    vec2 drift=.5*size*(L.xy-ndc*L.w);
    vec3 light=vec3(drift*lens.pitch+ray*L.w,L.w);
    float cosine=dot(normal,light);
    if (cosine<=.025) return 0.;
    float stepM=.30/7.;
    float hit=0.;
    for(int i=0;i<7;++i) {
        float t=(float(i)+.45+jitter)*stepM;
        float rayZ=z+t*L.w;
        if(rayZ<=0.) break;
        ivec2 q=p+ivec2(round(t*drift/rayZ));
        if (any(lessThan(q,ivec2(0))) || any(greaterThan(q,limit))) break;
        // A pixel is a blocker only if above the receiver plane and
        // just in front of the ray. Reject disjoint foreground layers.
        vec3 d=sampleDelta(lens,p,q-p,ray,z,limit);
        float gap=rayZ-(z+d.z);
        float front=smoothstep(.001+.21*pixel,.005+.58*pixel,gap);
        float thick=1.-smoothstep(.041+pixel,.092+pixel,gap);
        float raised=smoothstep(.0005+.24*pixel,.004+pixel,dot(normal,d));
        hit=max(hit,front*thick*raised*(1.-smoothstep(.18,.32,t)));
    }
    return hit*smoothstep(.025,.23,cosine)*(1.-smoothstep(16.,27.,z))*scene.eye.w;
}

void main() {
    ivec2 size=textureSize(depthImage,0);
    ivec2 p=2*ivec2(gl_FragCoord.xy);
    Lens lens=camera(vec2(size));
    float depth=texelFetch(depthImage,p,0).r;
    float z=linearZ(lens,depth);
    outOcclusion=vec4(0.);
    if (depth==(scene.settings.w>0. ? 0. : 1.) || (!lens.ortho && z>=45.)) return;
    vec2 ray=pixelRay(lens,p,size-1);
    float pixel=lens.pitch.y*(lens.ortho ? 1. : z);
    vec3 n=receiverNormal(lens,p,size-1,ray,z,pixel);
    if (dot(n,n)<.5) return;
    float jitter=fract(52.9829189*fract(dot(floor(gl_FragCoord.xy),vec2(.06711056,.00583715))));
    float ao=scene.optics.y>0. ? gtao(lens,p,size-1,ray,z,pixel,n,jitter) : 0.;
    float blocked=0.;
    if(scene.optics.z>0. && !lens.ortho && scene.eye.w>0. && scene.lightDirection.w>0. && z<27.)
        blocked=contact(lens,p,size-1,ray,z,pixel,n,jitter);
    // 11 exact integer bits in binary16, two octahedral normal channels
    // and linear eye depth. Depth zero denotes a rejected receiver.
    vec2 oct=n.xy/dot(abs(n),vec3(1.));
    if(n.z>0.) oct=(1.-abs(oct.yx))*mix(vec2(-1.),vec2(1.),greaterThanEqual(oct,vec2(0.)));
    outOcclusion=vec4(oct,z,round(ao*63.)+64.*round(blocked*31.));
}
