#include "common/optical_math.glsl"
const vec3 rec709=vec3(.2126,.7152,.0722);
float karisWeight(vec3 c) {
    return karis(dot(c,rec709));
}
// The atmosphere is composited at Tone. Empty clear-sky rays still
// contribute the projected solar disk through its optical column.
vec3 sourceRadiance(sampler2D image,ivec2 pixel) {
    vec4 hdr=texelFetch(image,pixel,0);
#ifdef SW_CORE_ONLY
    return hdr.rgb;
#else
    if (hdr.a>0. || scene.windPlanet.w<=0. || scene.sky.w>=.03 || scene.cloudParams.z>=.03 ||
        scene.weatherSurface.w<0. || scene.settings.z>0.) return hdr.rgb;
    vec4 sun=scene.viewProjection*vec4(scene.lightDirection.xyz,0.);
    if (sun.w<=0.) return vec3(0.);
    vec2 ndc=2.*(vec2(pixel)+.5)/vec2(textureSize(image,0))-1.;
    mat4 rows=transpose(scene.viewProjection);
    vec2 d=(ndc*sun.w-sun.xy)/vec2(length(rows[0].xyz),length(rows[1].xyz));
    float solar=length(d)/.004625;
    if (solar>=1.18) return vec3(0.);
    float limb=.36+.64*sqrt(max(0.,1.-solar*solar));
    return vec3(110.,102.,92.)*limb*(1.-smoothstep(.84,1.18,solar))
           *sunPath(max(eyeHeight(),0.),dot(scene.lightDirection.xyz,scene.sky.xyz));
#endif
}
// Threshold in scene units, independent of iris adaptation. Saturated
// indicators get the same soft toe as a broadband source of equal peak.
vec3 luminous(vec3 c) {
    float peak=max(c.r,max(c.g,c.b));
    return c*opticalToe(peak,scene.scatter.z,scene.scatter.w);
}
