// Right, down and forward are the camera axes after Vulkan's Y flip.
// Reconstruct distances in view space, never subtract survey coordinates.
struct Lens {
    vec2 pitch;        // metres per pixel at z = 1
    vec2 clip;         // perspective d = A - B/z or orthographic slope
    bool ortho;
    vec2 axisOffset;
};
Lens camera(vec2 size) {
    mat4 rows = transpose(scene.viewProjection);
    bool ortho = scene.settings.z > .5;
    vec2 shift=vec2(0.);
    // Remove the principal-point shift from off-axis perspective rows.
    vec3 right = rows[0].xyz, down = rows[1].xyz;
    if (!ortho) {
        vec3 axis = normalize(rows[3].xyz);
        shift=vec2(dot(right,axis),dot(down,axis));
        right -= dot(right,axis)*axis;
        down -= dot(down,axis)*axis;
    }
    vec2 pitch = 2. / size / vec2(length(right), length(down));
    float A = ortho ? length(rows[2].xyz)
                    : dot(rows[2].xyz,rows[3].xyz) / max(dot(rows[3].xyz,rows[3].xyz),1.e-8);
    return Lens(pitch,vec2(A,A * rows[3].w - rows[2].w),ortho,.5*shift*size);
}
float linearZ(Lens lens, float depth) {
    if (scene.settings.w>0.) return scene.settings.w/max(depth,1.e-9);
    return lens.ortho ? depth / max(lens.clip.x,1.e-8)
                      : lens.clip.y / max(lens.clip.x-depth,1.e-7);
}

// Reconstruct only a local delta. For perspective, both pixels share
// the term from the centre ray and have a distinct lateral offset.
vec3 sampleDelta(Lens lens, ivec2 px, ivec2 reach, vec2 ray, float centre, ivec2 limit) {
    ivec2 q = clamp(px+reach,ivec2(0),limit);
    float z = linearZ(lens,texelFetch(depthImage,q,0).r);
    float dz = z-centre;
    vec2 offset = vec2(q-px)*lens.pitch;
    return vec3(lens.ortho ? offset : offset*z+ray*dz, dz);
}

// Use the continuous side of an edge, rejecting subpixel silhouettes
// whose only neighbours on an axis belong to other objects.
vec3 receiverNormal(Lens lens,ivec2 px,ivec2 limit,vec2 ray,float z,float pixel) {
    vec3 l=-sampleDelta(lens,px,ivec2(-1, 0),ray,z,limit);
    vec3 r= sampleDelta(lens,px,ivec2( 1, 0),ray,z,limit);
    vec3 t=-sampleDelta(lens,px,ivec2( 0,-1),ray,z,limit);
    vec3 b= sampleDelta(lens,px,ivec2( 0, 1),ray,z,limit);
    vec3 dx=px.x>0 && (px.x==limit.x || abs(l.z)<abs(r.z)) ? l : r;
    vec3 dy=px.y>0 && (px.y==limit.y || abs(t.z)<abs(b.z)) ? t : b;
    if (max(abs(dx.z),abs(dy.z)) > 12.*pixel) return vec3(0.);
    vec3 n=cross(dy,dx);
    return n*inversesqrt(max(dot(n,n),1.e-18));
}

vec2 pixelRay(Lens lens,ivec2 px,ivec2 limit) {
    return (vec2(px)-.5*vec2(limit)-lens.axisOffset)*lens.pitch;
}
