#ifndef OMG_TRANSPORT
layout(set = 0, binding = 10) uniform sampler2D occlusionImage;
#endif

vec3 unpackNormal(vec2 oct) {
    vec3 n=vec3(oct,1.-dot(abs(oct),vec2(1.)));
    n.xy+=min(n.z,0.)*mix(vec2(-1.),vec2(1.),greaterThanEqual(oct,vec2(0.)));
    return normalize(vec3(n.xy,-n.z));
}

// Polynomial approximation of multiple diffuse bounces in linear space.
vec3 bouncedVisibility(float v,vec3 reflectance) {
    vec3 a=2.0404*reflectance-.3324;
    vec3 b=-4.7951*reflectance+.6417;
    vec3 c=2.7552*reflectance+.6903;
    return clamp(((v*a+b)*v+c)*v,vec3(v),vec3(1.));
}

vec3 surfaceVisibility(Lens lens,ivec2 p,ivec2 limit,float z) {
    if ((scene.optics.y<=0. && scene.optics.z<=0.) || z>=45.) return vec3(1.);
    vec2 ray=pixelRay(lens,p,limit);
    float pixel=lens.pitch.y*(lens.ortho ? 1. : z);
    vec3 n=receiverNormal(lens,p,limit,ray,z,pixel);
    vec2 blocked=vec2(0.);
    float total=0.;
    // Symmetric quadratic footprint at even pixels. At odd pixels the
    // third sample is near the support boundary on the opposite side.
    ivec2 origin=p/2-1;
    for(int i=0;i<9;++i) {
        ivec2 q=clamp(origin+ivec2(i%3,i/3),ivec2(0),limit/2);
        vec4 sampleAO=texelFetch(occlusionImage,q,0);
        vec2 offset=vec2(2*q-p);
        vec2 xy=offset*lens.pitch;
        float dz=sampleAO.z-z;
        vec3 d=vec3(lens.ortho ? xy : xy*sampleAO.z+ray*dz,dz);
        // Compare distance to the local plane, not just axial depth.
        float plane=abs(dot(d,n));
        float weight=(1.-smoothstep(pixel,3.*pixel,plane))
                     *smoothstep(.72,.97,dot(n,unpackNormal(sampleAO.xy)))
                     *float(sampleAO.z>0. && abs(dz)<24.*pixel);
        vec2 spatial=1.-offset*offset*.105;
        weight*=spatial.x*spatial.x*spatial.y*spatial.y;
        blocked+=weight*vec2(mod(sampleAO.a,64.)/63.,floor(sampleAO.a/64.)/31.);
        total+=weight;
    }
    blocked/=max(total,.25);
    vec4 hdr=texelFetch(hdrImage,p,0);
    if (scene.settings.w==0. && skinSample(hdr.a)) return vec3(1.-blocked.x);
    vec4 material=texelFetch(specularImage,p,0);
    vec3 ao=scene.optics.w==0. ? vec3(1.-blocked.x) : bouncedVisibility(1.-blocked.x,clamp(material.rgb,0.,1.));
    // Leave luminous emitters and highlights intact. Small contact shadows
    // attenuate only the directional share, including shadow-map visibility.
    float bright=max(max(hdr.r,hdr.g),hdr.b);
    ao=mix(ao,vec3(1.),smoothstep(1.,3.,bright));
    return mix(ao,vec3(1.-.72*blocked.y),material.a);
}
