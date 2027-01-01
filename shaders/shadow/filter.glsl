layout(set = 0, binding = 2) uniform sampler2D shadowMap;

#if PCF_RADIUS == 1
// Gather returns (left bottom, right bottom, right top, left top) in UV
// coordinates. Interpolate comparison results, never the depths themselves.
float compareQuad(vec2 center, vec2 x, vec2 y, float receiver) {
    vec4 z = textureGather(shadowMap, center);
    return dot(step(vec4(receiver), z), x.xyyx * y.yyxx);
}
// Balanced prefixes at 12 and 16 taps. Each position integrates four
// comparisons so a single moving subtexel edge never switches as a block.
float diskPCF(vec2 uv,vec2 size,float receiver,int taps) {
    const vec2 poisson[16] = vec2[16](
        vec2(-.171,.204), vec2(.171,-.204), vec2(.441,.237), vec2(-.441,-.237),
        vec2(-.284,-.684),vec2(.284,.684), vec2(.618,-.518),vec2(-.618,.518),
        vec2(.949,.099),vec2(-.949,-.099),vec2(-.219,.936),vec2(.219,-.936),
        vec2(.530,.819),vec2(-.530,-.819),vec2(.442,-.113),vec2(-.442,.113));
    // Every rotated tap is within one texel. Its bilinear footprint
    // therefore lies inside these four gathers even at subpixel offsets.
    // Flat visibility is exact and needs no trigonometry or disk loop.
    vec2 lo=floor(uv*size-.5)/size;
    vec2 hi=lo+2./size;
    vec4 votes=step(vec4(receiver),textureGather(shadowMap,lo))
              +step(vec4(receiver),textureGather(shadowMap,hi))
              +step(vec4(receiver),textureGather(shadowMap,vec2(lo.x,hi.y)))
              +step(vec4(receiver),textureGather(shadowMap,vec2(hi.x,lo.y)));
    float count=dot(votes,vec4(1.));
    if (count==0. || count==16.) return count/16.;
    float ign=fract(52.9829189*fract(dot(floor(gl_FragCoord.xy),vec2(.06711056,.00583715))));
    float angle=3.14159265*ign;
    vec2 axis=vec2(cos(angle),sin(angle));
    mat2 disk=1.02*mat2(axis,vec2(-axis.y,axis.x));
    float sum=0.;
    for(int i=0;i<12;++i) {
        vec2 q=uv*size+disk*poisson[i];
        vec2 w=fract(q-.5);
        sum+=compareQuad(q/size,vec2(1.-w.x,w.x),vec2(1.-w.y,w.y),receiver);
    }
    for(int i=12;i<taps;++i) {
        vec2 q=uv*size+disk*poisson[i];
        vec2 w=fract(q-.5);
        sum+=compareQuad(q/size,vec2(1.-w.x,w.x),vec2(1.-w.y,w.y),receiver);
    }
    return sum/float(taps);
}
#endif

float biasedVisibility(vec4 lightSpace, float bias, int taps) {
    if (scene.eye.w == 0. || lightSpace.w <= .00001)
        return 1.;
    vec3 ndc = lightSpace.xyz / lightSpace.w;
    vec2 uv = ndc.xy * .5 + .5;
    if (any(lessThan(uv, vec2(0))) || any(greaterThan(uv, vec2(1))) || ndc.z <= 0 || ndc.z >= 1)
        return 1.;
    float receiver = ndc.z - bias;
#if PCF_RADIUS == 1
    vec2 size = vec2(textureSize(shadowMap, 0));
    float value;
    if (taps>0) value=diskPCF(uv,size,receiver,taps);
    else {
        // A sliding 3x3 box overlaps four columns and rows. Gather disjoint
        // 2x2 quads about exact texel boundaries, independent of UV rounding.
        vec2 point = uv * size - .5;
        vec2 origin = floor(point);
        vec2 f = point - origin;
        vec2 a = origin / size;
        vec2 b = (origin + 2.) / size;
        vec2 left = vec2(1. - f.x, 1.), right = vec2(1., f.x);
        vec2 top = vec2(1. - f.y, 1.), bottom = vec2(1., f.y);
        value = (compareQuad(a, left, top, receiver)
                     + compareQuad(vec2(b.x, a.y), right, top, receiver)
                     + compareQuad(vec2(a.x, b.y), left, bottom, receiver)
                     + compareQuad(b, right, bottom, receiver)) / 9.;
    }
#else
    float value = float(receiver <= textureLod(shadowMap, uv, 0.).r);
#endif
    float strength = scene.eye.w;
#ifndef SW_PBR
    if ((scene.sky.w < -.5 || planetary() || scene.settings.w > 0.) && scene.settings.z <= 0.) {
        // The local shadow map follows the eye. Fade its border in
        // light space before a receiver leaves the finite projection.
        float edge = max(abs(ndc.x), abs(ndc.y));
        strength *= 1. - smoothstep(.74, 1., edge);
        strength *= smoothstep(0., .05, min(ndc.z, 1.-ndc.z));
    }
#endif
    return mix(1., value, strength);
}

float visibility(vec4 lightSpace, vec3 normal, float cosine) {
#if PCF_RADIUS == 1
    if (scene.optics.x>0.) {
        if (scene.lightDirection.w==0.) return 0.;
        // The raster slope bias already spans the disk. Lift a fraction
        // of a texel along the geometric normal instead of using the same
        // depth offset for a portrait, a street and a whole valley.
        mat3 rows=transpose(mat3(scene.lightVP));
        float texel=2./(length(rows[0])*float(textureSize(shadowMap,0).x));
        float slope=1.-cosine;
        vec4 lift=scene.lightVP*vec4(normal*(texel*.34*slope),0.);
        return biasedVisibility(lightSpace+lift,texel*length(rows[2])*(.14+.29*slope),
                                int(scene.optics.x));
    }
#endif
    return biasedVisibility(lightSpace,max(.00008,.0008*(1.-cosine)),0);
}
