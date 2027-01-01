// Single-scattered radiance, before lens response. Lengths are in metres.
// The distant sky already integrates the molecular and cloud columns.
float shaftPhase(float mu, float g) {
    float d = 1. + g*g - 2.*g*mu;
    return (.07957747 * (1. - g*g)) * inversesqrt(d) / d;
}

vec3 sunColumn(vec3 eye, vec3 ray, float reach, float haze, ivec2 pixel) {
    vec3 sun = scene.lightDirection.xyz;
    float elevation = dot(sun, scene.sky.xyz);
    if (scene.eye.w == 0. || scene.lightDirection.w == 0. || elevation <= 0.)
        return vec3(0.);

    // Only integrate the part covered by the local orthographic shadow map.
    // Transform the ray once and advance it in light space.
    vec3 origin = (scene.lightVP * vec4(eye,1.)).xyz;
    vec3 slope = (scene.lightVP * vec4(ray,0.)).xyz;
    float extent = 1. / length(transpose(scene.lightVP)[0].xyz);
    float span = min(reach, min(420., 1.55 * extent));
    float low = 1. - smoothstep(.13,.62,elevation);
    float sigma = (.00012 + .00083*low + .0016*haze) * exp(-max(0.,scene.sunColor.w)/2800.);
    float opticalDepth = sigma * span;
    float frame = max(0.,scene.temporal.z);
    float ign = fract(52.9829189 * fract(dot(vec2(pixel) + 5.588238*frame, vec2(.06711056,.00583715))));
    vec3 stepLS = slope * (span/8.);
    vec3 q = origin + ign*stepLS;
    float visible = 0.;
    for (int i = 0; i < 8; ++i) {
        float edge = max(max(abs(q.x),abs(q.y)),abs(2.*q.z-1.));
        float cover = 1. - smoothstep(.80,1.,edge);
        float z = textureLod(shadowMap, q.xy*.5+.5, 0.).r;
        visible += cover * step(q.z-.00008,z);
        q += stepLS;
    }
    float phase = shaftPhase(dot(ray,sun),.56);
    float air = (1. - exp(-opticalDepth)) * (visible*.125) * scene.eye.w;
    return scene.sunColor.rgb * (scene.lightDirection.w * phase * air);
}

// Clip the camera ray to the finite spot cone and first opaque surface.
// Parameter x measures signed distance from closest approach to the emitter.
vec3 spotColumn(LocalLight lamp, vec3 eye, vec3 ray, float reach, float sigma, float rain) {
    float outer = lamp.directionOuter.w;
    if (outer <= 0.) return vec3(0.); // point lights and bounded interior emitters
    vec3 delta = eye - lamp.positionRange.xyz;
    float start = dot(delta, ray);
    float radius = lamp.positionRange.w;
    vec3 closest = delta - ray*start;
    float b2 = dot(closest,closest);
    if (b2 >= radius*radius) return vec3(0.);
    float chord = sqrt(radius*radius - b2);
    float lo = max(-chord,start), hi = min(chord,start+reach);
    if (lo >= hi) return vec3(0.);

    // (k + a*x) >= outer*sqrt(b2 + x*x). For a ray within the
    // aperture only the forward sheet of the double cone is admissible.
    vec3 axis = normalize(lamp.directionOuter.xyz);
    float a = dot(ray,axis), k = dot(closest,axis);
    float A = a*a - outer*outer;
    float B = a*k, disc = k*k + A*b2;
    if (disc < 0. || (A <= 0. && k <= 0.)) return vec3(0.);
    if (abs(A) < 1.e-5*outer*outer) {
        if (k <= 0.) return vec3(0.);
        float root = (outer*outer*b2 - k*k) / (2.*B);
        if (a > 0.) lo = max(lo,root);
        else hi = min(hi,root);
    } else {
        float s = outer*sqrt(disc);
        if (A < 0. || a > 0.) lo = max(lo,(-B+s)/A);
        if (A < 0. || a < 0.) hi = min(hi,(-B-s)/A);
    }
    if (lo >= hi) return vec3(0.);

    // Analytic integral of 1 / (x*x + b*b) over the clipped segment,
    // with a finite emitter footprint. Evaluate angular falloff at its
    // angular midpoint, which gives near-light samples the larger weight.
    float b = sqrt(b2+.16);
    float mass = (atan(hi/b)-atan(lo/b)) / b;
    vec2 mid = normalize(normalize(vec2(b,lo)) + normalize(vec2(b,hi)));
    float x = b * mid.y / mid.x;
    float r2 = x*x + b2;
    float invR = inversesqrt(max(.0001,r2));
    float cone = smoothstep(outer,lamp.params.x,(k+a*x)*invR);
    float radial = 1. - r2 / (radius*radius);
    float softness = smoothstep(0.,.38,hi-lo);
    // Rain scatters forward. Reduce lateral near-field glare without
    // attenuating the dry beam or the distant illuminated road.
    float nearGain = mix(1., r2/(r2+2.5), rain);
    float scatter = nearGain * sigma * mass * shaftPhase(-x*invR,mix(.34,.55,rain));
    scatter *= exp(-sigma*(x-start+r2*invR));
    return lamp.colorIntensity.rgb * (lamp.colorIntensity.w * cone * radial*radial * softness * scatter);
}

vec4 shafts(ivec2 halfPixel) {
    ivec2 p = halfPixel * 2;
    vec2 uv = (vec2(p)+.5) / vec2(textureSize(depthImage,0));
    float depth = texelFetch(depthImage,p,0).r;
    float z = min(60000.,viewDepth(depth));
#ifndef SW_CORE_ONLY
    if (scene.weatherSurface.w < 0.) return vec4(0.,0.,0.,z);
#endif
    vec3 eye, ray;
    float reach;
    if (scene.settings.z > .5) {
        eye = positionAt(uv,0.);
        ray = normalize(positionAt(uv,1.)-eye);
        reach = z;
    } else {
        eye = cameraEye();
        // Unproject a finite point also for empty reverse-Z rays.
        ray = normalize(positionAt(uv,scene.settings.w > 0. ? .5 : .99) - eye);
        reach = z / dot(ray,transpose(scene.viewProjection)[3].xyz);
    }
#ifdef SW_CORE_ONLY
    const float haze = 0., rain = 0.;
#else
    float wet = unpackUnorm4x8(uint(scene.weatherSurface.x)).x;
    float haze = 1. - exp(-scene.fogLightning.x*250. - scene.weatherMotion.y*.09 - wet*.24);
    float rain = smoothstep(0.,1.,scene.weatherMotion.y);
#endif
    vec3 energy = sunColumn(eye,ray,reach,haze,halfPixel);
    float sigma = .0016 + .0055*haze/(1.+4.*haze*rain);
    for (int i = 0; i < int(scene.settings.y); ++i)
        energy += spotColumn(scene.lights[i],eye,ray,reach,sigma,rain);
    return vec4(energy,z);
}
