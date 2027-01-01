#version 450
#ifdef OMG_ALPHA_CUTOUT
#extension GL_EXT_terminate_invocation : require
#endif
#define SW_PBR
#include "common/scene.glsl"
#include "common/draw.glsl"
#ifdef OMG_ALPHA_CUTOUT
#include "common/coverage.glsl"
#include "common/cutout.glsl"
#endif
#include "lighting/brdf.glsl"
#include "shadow/filter.glsl"
#include "material/occlusion.glsl"
#include "material/transport.glsl"

layout(location=0) in vec3 world;
layout(location=1) in vec3 n;
layout(location=2) in vec3 vertexColor;
layout(location=3) in vec4 t;
layout(location=4) in vec2 texCoord;
layout(location=5) in vec4 lightSpace;
// Keep the common vertex stage interface without interpreting legacy metadata.
layout(location=6) in vec2 surfaceData;
layout(location=7) in vec4 substrate;
layout(location=8) in vec4 ecology;
layout(location=9) in vec4 previousClip;
layout(set=0,binding=1) uniform sampler2D albedoMap;
layout(set=0,binding=3) uniform sampler2D normalMap;
layout(set=0,binding=7) uniform sampler2D ormMap;
layout(location=0) out vec4 outColor;
layout(location=1) out vec4 outSpecular;
layout(location=2) out vec4 outSurface;

void main() {
    uint flags = pbrFactors();
    vec4 base = (flags & 1u) != 0u ? texture(albedoMap,texCoord) : vec4(1.);
    vec3 orm = (flags & 4u) != 0u ? texture(ormMap,texCoord).rgb : vec3(1.);
    vec3 V = scene.settings.z > 0. ? unitVector(-scene.inverseVP[2].xyz)
           : unitVector((scene.settings.w > 0. ? vec3(0.) : scene.eye.xyz) - world);
    vec3 geom = unitVector(n);
    if (dot(geom,V) < 0.) geom = -geom;
    vec3 N = geom;
    if ((flags & 2u) != 0u) {
        vec3 T = unitVector(t.xyz - geom*dot(geom,t.xyz));
        vec3 B = cross(geom,T) * t.w;
        vec3 mapped = texture(normalMap,texCoord).xyz * 2. - 1.;
        N = unitVector(geom*max(.001,mapped.z) + (T*mapped.x + B*mapped.y)*drawData.factors.y);
    }
    vec3 albedo = clamp(drawData.baseMetal.rgb * vertexColor * base.rgb,0.,1.);
    float metal = clamp(drawData.baseMetal.a * orm.b,0.,1.);
    float rough = filteredRoughness(clamp(drawData.emissiveRough.a * orm.g,.045,1.),specularVariance(N));
#ifdef OMG_ALPHA_CUTOUT
    cutout(base.a,world);
#endif
    Surface s = Surface(albedo,mix(vec3(.04),albedo,metal),metal,rough);
    vec3 L = unitVector(scene.lightDirection.xyz);
    float shadow = visibility(lightSpace,geom,max(0.,dot(geom,L)));
    vec3 solar = scatter(s,N,V,L) * scene.sunColor.rgb * (shadow*scene.lightDirection.w);
    vec3 hdr = solar + drawData.emissiveRough.rgb + combined(environment(s,N,V)) * (orm.r*drawData.factors.x);
    for (int i=0; i<int(scene.settings.y); ++i) {
        LocalLight lamp = scene.lights[i];
        vec3 toLight = lamp.positionRange.xyz - world;
        float d2 = dot(toLight,toLight);
        float range = lamp.positionRange.w;
        if (range <= 0. || d2 >= range*range) continue;
        L = unitVector(toLight);
        float fade = 1. - d2/(range*range);
        float outer = lamp.directionOuter.w;
        if (outer >= -1.) {
            float cosine = dot(-L,lamp.directionOuter.xyz);
            fade *= clamp((cosine-outer)/max(.00001,lamp.params.x-outer),0.,1.);
        }
        hdr += scatter(s,N,V,L) * lamp.colorIntensity.rgb * (lamp.colorIntensity.w*fade*fade/max(.0001,d2));
    }
    float alpha = (flags & 8u) != 0u ? pbrOpacity()*base.a : 1.;
    outColor = vec4(max(hdr,vec3(0.)),alpha);
    outSpecular = occlusionMaterial(s,solar,outColor.rgb);
    outSurface = transportSurface(N,rough,previousClip);
}
