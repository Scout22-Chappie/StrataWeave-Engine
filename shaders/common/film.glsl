#include "common/scatter.glsl"
layout(set=0,binding=11) uniform sampler2D haloImage;
layout(set=0,binding=12) uniform sampler2D adaptedImage;
float iris;
vec3 diffusion;
void prepareLens(sampler2D image,ivec2 p) {
    vec2 uv=gl_FragCoord.xy/vec2(textureSize(image,0));
    float ev=scene.lens.z>0. ? texelFetch(adaptedImage,ivec2(0),0).r : 0.;
    vec2 corner=2.*uv-1.;
    iris=scene.settings.x*exp2(ev)*(1.-scene.lens.x*smoothstep(.68,2.,dot(corner,corner)));
    diffusion=vec3(0.);
    if (scene.scatter.x>0.) {
        uv=(vec2(p)+.5)/vec2(textureSize(image,0));
        vec3 core=luminous(sourceRadiance(image,p));
        if (any(greaterThan(core,vec3(0.)))) {
            // Remove exactly the normalized share sent to the first 2x2
            // footprint. A suppressed single-pixel spike stays in the core.
            float w=karisWeight(core), total=w;
            for (int i=1;i<4;++i) {
                ivec2 q=min(p^ivec2(i&1,i>>1),textureSize(image,0)-1);
                total+=karisWeight(luminous(sourceRadiance(image,q)));
            }
            core*=4.*w/total;
        }
        diffusion=scene.scatter.x*(textureLod(haloImage,uv,0.).rgb-core);
    }
}

// Five-tap RCAS in linear light before the film curve. Resolve copies
// the negative browser tag into alpha. Never sharpen the history itself.
vec3 resolvedRadiance(sampler2D image,ivec2 p) {
    vec4 c=texelFetch(image,p,0);
    if (scene.temporal.z<0. || c.a<0.) return c.rgb;
    ivec2 end=textureSize(image,0)-1;
    vec4 n=texelFetch(image,max(p-ivec2(0,1),ivec2(0)),0);
    vec4 s=texelFetch(image,min(p+ivec2(0,1),end),0);
    vec4 e=texelFetch(image,min(p+ivec2(1,0),end),0);
    vec4 w=texelFetch(image,max(p-ivec2(1,0),ivec2(0)),0);
    if (min(min(n.a,s.a),min(e.a,w.a))<0.) return c.rgb;
    vec3 lo=min(min(n.rgb,s.rgb),min(e.rgb,w.rgb));
    vec3 hi=max(max(n.rgb,s.rgb),max(e.rgb,w.rgb));
    // A common negative lobe preserves hue. Constrain undershoot by
    // available shadow detail and limit overshoot to the local HDR range.
    vec3 bound=lo/max(4.*hi,vec3(.0001));
    float lobe=-min(.085,min(bound.r,min(bound.g,bound.b)));
    vec3 sharp=(c.rgb+lobe*(n.rgb+s.rgb+e.rgb+w.rgb))/(1.+4.*lobe);
    return clamp(sharp,min(lo,c.rgb),max(hi,c.rgb));
}

// AgX-inspired gamut compression and log exposure. Return display-linear
// RGB: the sRGB attachment handles the transfer after overlay compositing.
#include "common/draw.glsl"
layout(set = 0, binding = 1) uniform sampler2D uiImage;

// Software paint stores premultiplied sRGB bytes in BGRA order. Reconstruct
// straight color before decoding, then source-over in display-linear light.
vec3 compositeUi(vec3 base, ivec2 extent) {
    if (drawData.factors.x == 0.) return base;
    vec4 paint = textureLod(uiImage, gl_FragCoord.xy / vec2(extent), 0.).bgra;
    if (paint.a == 0.) return base;
    vec3 c = paint.rgb / paint.a;
    vec3 linear = mix(pow((c+.055)/1.055, vec3(2.4)), c/12.92, lessThanEqual(c, vec3(.04045)));
    return mix(base, linear, paint.a);
}
vec3 film(vec3 radiance) {
    const mat3 inset = mat3(.842479, .042328, .042375,
                            .078434, .878469, .078434,
                            .079224, .079166, .879142);
    const mat3 outset = mat3(1.196879, -.052896, -.052972,
                             -.098021, 1.151903, -.098044,
                             -.099030, -.098962, 1.151074);
    vec3 x = inset * max((radiance+diffusion) * iris, vec3(0.));
    // Pivot contrast at middle gray, then fit a smooth sigmoid over 16.5 stops.
    vec3 logRGB=log2(max(x,vec3(.00001)));
    // Contrast pivot at 18 percent with a gentler toe below -5 stops.
    logRGB+=scene.lens.y*(.045*(logRGB+2.474)+.58*(1.-smoothstep(vec3(-8.),vec3(-4.),logRGB)));
    x=clamp((1.11*logRGB+12.80)/16.5,0.,1.);
    x = (((((15.5*x-40.14)*x+31.96)*x-6.868)*x+.4298)*x+.1191)*x-.00232;
    x = pow(max(outset * x, vec3(0.)), vec3(2.2));
    float y=dot(x,rec709);
    float saturation=mix(1.07,1.025-.35*smoothstep(.60,1.,y),scene.lens.y);
    return clamp(mix(vec3(y),x,saturation),0.,1.);
}
