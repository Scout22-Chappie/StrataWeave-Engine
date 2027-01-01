#version 450
#include "common/scene.glsl"
#include "common/draw.glsl"
layout(set=0,binding=2) uniform sampler2D shadowMap;
layout(set=0,binding=4) uniform sampler2D hdrImage;
layout(set=0,binding=6) uniform sampler2D depthImage;
layout(set=0,binding=10) uniform sampler2D source0;
layout(set=0,binding=11) uniform sampler2D source1;
layout(set=0,binding=12) uniform sampler2D source2;
layout(set=0,binding=13) uniform sampler2D surfaceImage;
layout(set=0,binding=14) uniform sampler2D source3;
layout(set=0,binding=15) uniform sampler2D source4;
layout(location=0) out vec4 result;
#include "postprocess/depth.glsl"
#include "common/walk_coverage.glsl"
#define OMG_TRANSPORT
#define occlusionImage source3
#define specularImage source4
#include "postprocess/upsample.glsl"

Lens projection;
float viewDepth(float d) { return min(60000.,linearZ(projection,d)); }
vec3 cameraEye() { return scene.settings.w>0. ? vec3(0.) : scene.eye.xyz; }
vec3 positionAt(vec2 uv,float d) {
    vec4 v=scene.inverseVP*vec4(2.*uv-1.,scene.settings.w>0. ? .5 : d,1.);
    if (scene.settings.w>0.)
        return v.xyz * (viewDepth(d)/dot(v.xyz,transpose(scene.viewProjection)[3].xyz));
    return v.xyz/v.w;
}
uvec2 surfaceCodes(vec2 s) {
    uint word=packHalf2x16(abs(s));
    return uvec2(word&65535u,word>>16u)-0x2000u;
}
void decodeSurface(vec4 s,out vec3 n,out float rough) {
    vec2 raw=vec2(surfaceCodes(s.xy)&2047u);
    vec2 bits=floor(raw/256.);
    rough = s.x>0. ? dot(bits,vec2(1.,8.))/63. : 1.;
    vec2 enc=(raw-256.*bits-128.)/127.;
    n=vec3(enc,1.-dot(abs(enc),vec2(1.)));
    n.xy+=min(0.,n.z)*mix(vec2(-1.),vec2(1.),greaterThanEqual(n.xy,vec2(0.)));
    n=normalize(n);
}
#include "postprocess/reflections.glsl"
#include "postprocess/shafts.glsl"

vec4 reduceZ(ivec2 q, bool first) {
    ivec2 limit=(first ? textureSize(depthImage,0) : textureSize(source0,0))-1;
    vec2 range=vec2(60000.,0.);
    for (int i=0;i<4;++i) {
        ivec2 p=min(q*2+ivec2(i&1,i>>1),limit);
        vec2 d=first ? vec2(viewDepth(texelFetch(depthImage,p,0).r)) : texelFetch(source0,p,0).rg;
        range=vec2(min(range.x,d.x),max(range.y,d.y));
    }
    return vec4(range,0.,0.);
}
vec3 toYCoCg(vec3 c) {
    return vec3(dot(c,vec3(.25,.5,.25)),.5*(c.r-c.b),.5*c.g-.25*(c.r+c.b));
}
vec3 toRGB(vec3 c) { return vec3(c.x+c.y-c.z,c.x+c.z,c.x-c.y-c.z); }

// Reconstruct only from the same depth layer. Reflectance confidence is
// integrated in premultiplied form to avoid darkening at misses.
vec3 transportAt(ivec2 p, float z, vec4 surface, vec3 base) {
    vec3 n;
    float rough;
    decodeSurface(surface,n,rough);
    bool reflectHere=scene.transport.z>0. && rough<.53;
    bool volume=scene.transport.w>0.;
    if (!reflectHere && !volume) return base;
    vec4 bounce=vec4(0.);
    vec3 light=vec3(0.);
    float coverage=0., support=0., valid=0.;
    float closest=60000.;
    vec3 nearLight=vec3(0.);
    ivec2 q=p/2;
    float layer=surface.y<0. ? surface.z : z;
    ivec2 limit=(textureSize(depthImage,0)-1)/2;
    // The 3x3 quadratic kernel gives half-res hits support on both
    // sides even at even pixel centres. Opaque matte surfaces only need 2x2.
    for(int i=0;i<(reflectHere ? 9 : 4);++i) {
        ivec2 offset=reflectHere ? ivec2(i%3,i/3)-1 : ivec2(i&1,i>>1);
        ivec2 k=clamp(q+offset,ivec2(0),limit);
        vec2 delta=abs(.5*vec2(p-2*k));
        vec2 linear=1.-delta;
        if (reflectHere) {
            vec2 edge=1.5-delta;
            linear=mix(.75-delta*delta,.5*edge*edge,greaterThan(delta,vec2(.5)));
        }
        float spatial=linear.x*linear.y;
        vec4 haze=volume ? texelFetch(source1,k,0) : vec4(0.);
        float sampleZ=volume ? haze.w : viewDepth(texelFetch(depthImage,k*2,0).r);
        float dz=sampleZ-z;
        // A short column is safe at a curb. Never extend a far column
        // through a nearer silhouette when the bilateral footprint is empty.
        if (abs(dz)<closest && dz<=.008*max(1.,z)) {
            closest=abs(dz);
            nearLight=haze.rgb;
        }
        float w=spatial*(1.-smoothstep(.008,.04,abs(dz)/max(1.,z)));
        light+=w*haze.rgb;
        coverage+=w;
        if (reflectHere) {
            vec3 normal;
            float r;
            vec4 tap=texelFetch(surfaceImage,2*k,0);
            decodeSurface(tap,normal,r);
            float tapZ=tap.y<0. ? tap.z : sampleZ;
            float plane=1.-smoothstep(.008,.04,abs(layer-tapZ)/max(1.,layer));
            float same=spatial*plane*smoothstep(.65,.95,dot(n,normal))*(1.-smoothstep(.06,.2,abs(rough-r)));
            vec4 hit=texelFetch(source0,k,0);
            bounce+=vec4(hit.rgb,1.)*(hit.a*same);
            support+=same;
            valid+=same*smoothstep(0.,.02,hit.a);
        }
    }
    float fill=max(0.,.18-coverage);
    vec3 column=(light+fill*nearLight)/(coverage+fill);
    // Isolated misses on a smooth lobe should not punch sky-coloured
    // holes in a coherent reflection. Bound reconstruction at silhouettes.
    float norm=mix(max(valid,.35*support),support,smoothstep(.15,.25,rough));
    return base+(bounce.rgb-base*bounce.a)/max(.18,norm)+column;
}

vec4 resolveHistory(ivec2 p) {
    vec4 surface=texelFetch(surfaceImage,p,0);
    vec3 center=texelFetch(hdrImage,p,0).rgb;
    float depth=texelFetch(depthImage,p,0).r;
    float z=viewDepth(depth);
    if (surface.x<0.) return vec4(center,-1.); // instrument pixels have no temporal footprint
    vec3 visibility=surfaceVisibility(projection,p,textureSize(depthImage,0)-1,z);
    vec3 current=transportAt(p,z,surface,center*visibility);
    vec2 coord=gl_FragCoord.xy*scene.temporal.xy;
    vec2 motion=surface.zw;
    bool transmitted=surface.y<0. && surface.w<0.;
    if (surface.y<0. && !transmitted) {
        vec2 code=vec2(mod(surface.w,64.),floor(surface.w/64.))-vec2(31.,15.);
        motion=code*abs(code)*.125*scene.temporal.xy;
        z=surface.z;
    }
    vec2 dz=vec2(surfaceCodes(surface.xy)>>11u);
    float expected=z*(1.+(dot(dz,vec2(1.,8.))-31.)/64.);
    if (transmitted) {
        // Keep the glass as the SSR origin but reproject the visible road
        // behind it, not the windscreen attached to the camera.
        if (z>=60000.) return vec4(current,z);
        vec4 prev=scene.previousVP*vec4(positionAt(coord,depth),1.);
        if (prev.w<=0.) return vec4(current,z);
        motion=.5*(prev.xy/prev.w+1.)-coord;
        expected=prev.w;
    }
    vec2 uv=coord+motion;
    if (scene.reprojection.z==0. || surface.x==0. ||
        any(lessThanEqual(uv,vec2(0.))) || any(greaterThanEqual(uv,vec2(1.)))) return vec4(current,z);
    vec4 old=textureLod(source2,uv,0.);
    float rejection=smoothstep(.012,.06,abs(old.w-expected)/max(1.,z));
    if (rejection>=1.) return vec4(current,z);
    vec3 mean=vec3(0.),moment=vec3(0.);
    ivec2 limit=textureSize(hdrImage,0)-1;
    for (int i=0;i<9;++i) {
        ivec2 pos=clamp(p+ivec2(i%3,i/3)-1,ivec2(0),limit);
        vec3 value=toYCoCg(texelFetch(hdrImage,pos,0).rgb);
        mean+=value;
        moment+=value*value;
    }
    mean/=9.;
    vec3 sigma=sqrt(max(vec3(0.),moment/9.-mean*mean));
    vec3 illumination=toYCoCg(current-center);
    mean+=illumination;
    vec3 box=max(1.25*sigma,vec3(.002)+abs(illumination)*.25);
    vec3 clipped=clamp(toYCoCg(old.rgb),mean-box,mean+box);
    float speed=length(motion/scene.temporal.xy);
    float weight=scene.reprojection.w*(1.-rejection)*mix(1.,.46,smoothstep(1.,16.,speed));
    vec3 finalColor=mix(toYCoCg(current),clipped,weight);
    return vec4(max(vec3(0.),toRGB(finalColor)),z);
}
void main() {
    projection=camera(vec2(textureSize(depthImage,0)));
    int pass=int(drawData.baseMetal.z);
    ivec2 q=ivec2(gl_FragCoord.xy);
    if (pass<16) result=reduceZ(q,pass==11);
    else if (pass==16) result=reflections(q);
    else if (pass==17) result=shafts(q);
    else result=resolveHistory(q);
}
