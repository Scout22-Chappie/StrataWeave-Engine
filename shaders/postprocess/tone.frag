#version 450
#include "common/scene.glsl"
#ifndef SW_CORE_ONLY
#define OMG_SKY_PASS
#include "lighting/atmosphere.glsl"
#endif
#include "common/film.glsl"

layout(set = 0, binding = 4) uniform sampler2D hdrImage;
layout(location = 0) out vec4 outColor;
layout(set=0,binding=14) uniform sampler2D resolvedImage;
#ifdef OMG_PLANET
layout(set = 0, binding = 6) uniform sampler2D depthImage;
layout(set = 0, binding = 8) uniform sampler2D specularImage;
#include "common/walk_coverage.glsl"
#include "postprocess/depth.glsl"
#include "postprocess/upsample.glsl"
#endif

void main() {
    prepareLens(hdrImage,ivec2(gl_FragCoord.xy));
    vec4 pixel = texelFetch(hdrImage, ivec2(gl_FragCoord.xy), 0);
    vec3 hdr = pixel.rgb;
    if (scene.temporal.w>0.) hdr=resolvedRadiance(resolvedImage,ivec2(gl_FragCoord.xy));
#ifdef OMG_PLANET
    if (scene.temporal.w==0. && scene.settings.w>0. && (scene.optics.y>0. || scene.optics.z>0.)) {
        ivec2 p=ivec2(gl_FragCoord.xy);
        ivec2 size=textureSize(depthImage,0);
        Lens lens=camera(vec2(size));
        float z=linearZ(lens,texelFetch(depthImage,p,0).r);
        hdr*=surfaceVisibility(lens,p,size-1,z);
    }
#endif
#ifndef SW_CORE_ONLY
    // Standalone metro supplies a local fog column without a planet.
    if (planetary() || (scene.fog.w > 0. && pixel.a < .5)) {
        vec2 ndc = 2. * gl_FragCoord.xy / vec2(textureSize(hdrImage,0)) - 1.;
        // Flight uses a camera-relative, reverse-Z projection. The opaque
        // HDR alpha records range in km, with zero reserved for empty rays.
        vec3 ray = normalize((scene.inverseVP*vec4(ndc, .5, 1.)).xyz);
        if (planetary()) {
            if (scene.weatherSurface.w < 0.) {
                // Geometry integrates its own path before transparent
                // blending. Only empty rays see the water column here.
                if (pixel.a == 0.)
                    hdr = underwaterRadiance(ray,vec3(0.),1.e5);
            } else hdr = atmosphericView(ray,hdr,pixel.a);
        } else {
            float elevation = max(0.,dot(ray, scene.sky.xyz));
            float optical = exp(-elevation * (5. - 3.*scene.sky.w));
            float alignment = max(0.,dot(ray, scene.lightDirection.xyz));
            vec3 zenith = hdr * vec3(.28,.49,.86);
            vec3 horizon = mix(hdr,vec3(dot(hdr,vec3(.23,.67,.10))),.63) * 1.75;
            hdr = mix(zenith,horizon,optical);
            hdr += scene.sunColor.rgb * scene.lightDirection.w * exp(-scene.sunColor.w/24000.)
                 * (.18*pow(alignment,32.)+3.*smoothstep(.99995,.99999,alignment));
        }
    }
#endif
    outColor = vec4(compositeUi(film(hdr), textureSize(hdrImage, 0)), 1.);
}
