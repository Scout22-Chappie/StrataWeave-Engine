// Min/max depths in metres. Level zero is the original depth buffer,
// and hierarchy levels 1..5 cover square blocks of 2..32 source pixels.
vec2 reflectionBounds(int level, ivec2 cell) {
    if (level == 5) return texelFetch(source4, cell, 0).rg;
    if (level == 4) return texelFetch(source3, cell, 0).rg;
    if (level == 3) return texelFetch(source2, cell, 0).rg;
    if (level == 2) return texelFetch(source1, cell, 0).rg;
    if (level == 1) return texelFetch(source0, cell, 0).rg;
    return vec2(viewDepth(texelFetch(depthImage, cell, 0).r));
}

// Filter hit radiance along a rotating cone diameter, without borrowing
// foreground highlights from a different depth layer. The minimum cone
// covers the angular error of the octahedral UNORM8 normal.
vec3 reflectedRadiance(vec2 hit, vec2 size, float depth, float rough, float travel, float noise) {
    vec3 radiance = textureLod(hdrImage, hit, 0.).rgb;
    float angle = 3.14159265 * noise;
    vec2 tap = vec2(cos(angle), sin(angle)) * min(2.5, .45 + max(.009,.09*rough*rough)*travel) / size;
    float weight = 1.;
    for (int i=-1; i<=1; i+=2) {
        vec2 q = hit + float(i) * tap;
        float z = viewDepth(texelFetch(depthImage, ivec2(q*size), 0).r);
        float w = .5 * (1. - smoothstep(.006, .02, abs(z-depth)/depth));
        radiance += w * textureLod(hdrImage, q, 0.).rgb;
        weight += w;
    }
    return radiance / weight;
}

vec4 reflections(ivec2 halfPixel) {
    ivec2 origin = 2*halfPixel;
    vec4 surface = texelFetch(surfaceImage, origin, 0);
    if (surface.x < 0.) return vec4(0.);
    vec3 N;
    float rough;
    decodeSurface(surface,N,rough);
    if (rough >= .53) return vec4(0.);
    vec2 size = vec2(textureSize(depthImage,0));
    vec2 pixel = vec2(origin)+.5;
    vec2 uv = pixel/size;
    float raw = texelFetch(depthImage,origin,0).r;
    if (surface.y>=0. && (raw <= 0. || raw >= 1.)) return vec4(0.);
    float z = surface.y<0. ? surface.z : viewDepth(raw);
    if (z >= 125.) return vec4(0.);

    bool ortho = scene.settings.z > .5;
    vec3 view = ortho ? normalize(transpose(mat3(scene.viewProjection))[2])
                      : normalize(positionAt(uv,surface.y<0. ? .5 : raw)-cameraEye());
    vec3 R = reflect(view,N);
    vec4 delta = scene.viewProjection * vec4(R,0.);
    float dz = ortho ? dot(view,R) : delta.w;

    // The projected ray is a line. Travel s in major-axis pixels maps to
    // distance t(s) = w0*s/(rate - s*dw), even for reversed infinite Z.
    // Traverse whole cells using the *interval* of ray depths in each.
    float w0 = ortho ? 1. : z;
    vec2 line = (.5*delta.xy - (uv-.5)*delta.w) * size;
    float rate = max(abs(line.x),abs(line.y));
    float reach = dz < 0. ? min(86.,.98*z/-dz) : 86.;
    float end = reach*rate/(w0+reach*delta.w);
    if (end < 2.) return vec4(0.);
    vec2 direction = line/rate;
    vec2 reciprocal = 1./max(abs(direction),vec2(1.e-6));
    vec2 front = step(vec2(0.),direction);
    float noise = fract(52.982 * fract(dot(pixel,vec2(.06711056,.00583715))
                                        + .067 * scene.temporal.z));
    float s = max(1.5 + noise,.035*rate/w0);
    if (s>=end) return vec4(0.);
    int level = 1;
    float distance0 = w0*s/(rate-s*delta.w);
    for (int k=0; k<32 && s<end; ++k) {
        vec2 q = pixel + s*direction;
        if (any(lessThan(q,vec2(0.))) || any(greaterThanEqual(q,size))) break;
        float side = float(1u << uint(level));
        vec2 grid = q/side;
        vec2 stepToEdge = abs(front-fract(grid))*side*reciprocal;
        float next = min(end,s + min(stepToEdge.x,stepToEdge.y) + .002);
        float distance1 = w0*next/(rate-next*delta.w);
        vec2 depths = z + dz*vec2(distance0,distance1);
        vec2 bounds = reflectionBounds(level,ivec2(grid));
        float thickness = .046 + .003 * bounds.x;
        float nearest = min(depths.x,depths.y);
        // A ray already behind the entire cell is occluded. Do not keep
        // searching for a bright surface behind a thin foreground object.
        if (nearest > bounds.y + thickness) break;
        if (max(depths.x,depths.y) >= bounds.x) {
            if (level>0) {
                --level;
                continue;
            }
            vec2 hit = (floor(q)+.5)/size;
            vec2 border = min(hit,1.-hit);
            if (any(lessThan(border*size,vec2(3.)))) break;
            float grazing = 1.-clamp(abs(dot(view,N)),0.,1.);
            float weight = min(.55,.04+.96*pow(grazing,5.));
            weight *= smoothstep(.005,.065,min(border.x,border.y));
            weight *= (1.-smoothstep(.27,.53,rough)) * (1.-smoothstep(90.,125.,z));
            weight *= 1.-smoothstep(.3,1.,(nearest-bounds.x)/thickness);
            // Reject short grazing hits inside the origin's quantized
            // tangent plane. Far lamps and shop windows retain full weight.
            float separation=distance1*abs(dot(N,R));
            float glossy=1.-smoothstep(.18,.35,rough);
            weight *= mix(1.,smoothstep(.035,.17,separation),glossy);
            weight *= smoothstep(.045,.27,distance1)*(1.-smoothstep(55.,86.,distance1));
            return vec4(reflectedRadiance(hit,size,bounds.x,rough,s,noise),weight);
        }
        s = next;
        distance0 = distance1;
        level = min(level+1,5);
    }
    return vec4(0.);
}
