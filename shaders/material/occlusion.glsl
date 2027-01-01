// Store irradiance-independent diffuse reflectance and the ratio of
// directional to total luminance, including lamp and emissive contributions.
vec4 occlusionMaterial(Surface s,vec3 solar,vec3 hdr) {
    const vec3 y=vec3(.2126,.7152,.0722);
    float share=clamp(dot(solar,y)/max(dot(hdr,y),1.e-6),0.,1.);
    return vec4(s.albedo*(1.-s.metal),share);
}
