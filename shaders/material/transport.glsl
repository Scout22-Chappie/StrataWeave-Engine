// Two FP16 channels carry 8+8 oct normal, 6 roughness and 6 signed
// relative view-depth bits. Bias codes into [0x2000,0x5fff] to keep every
// value finite and normal. Zero marks sky, negative X browser panels.
vec4 transportScreen() { return vec4(-1.,0.,0.,0.); }

vec4 transportSurface(vec3 n, float roughness, vec4 previous) {
    if (scene.temporal.w==0.) return vec4(0.);
    n /= dot(abs(n),vec3(1.));
    vec2 oct = n.z<0. ? (1.-abs(n.yx))*mix(vec2(-1.),vec2(1.),greaterThanEqual(n.xy,vec2(0.))) : n.xy;
    float r = round(clamp(roughness,0.,1.)*63.);
    vec2 bits = round((oct*.5+.5)*254.) + 1. + 256.*vec2(mod(r,8.),floor(r/8.));
    // Previous clip W includes the rigid body's own motion as well as the
    // camera. One quantization step is smaller than the history depth test.
    float dz=round(clamp((previous.w*gl_FragCoord.w-1.)*64.,-31.,31.))+31.;
    uvec2 code=uvec2(bits+2048.*vec2(mod(dz,8.),floor(dz/8.)))+0x2000u;
    vec2 packed=unpackHalf2x16(code.x|(code.y<<16u));
    vec2 motion = previous.w>0. ? .5*(previous.xy/previous.w+1.)-gl_FragCoord.xy*scene.temporal.xy
                                : vec2(2.);
    return vec4(packed,clamp(motion,vec2(-2.),vec2(2.)));
}
