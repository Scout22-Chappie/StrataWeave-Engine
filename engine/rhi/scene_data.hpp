#pragma once
#include "engine/renderer/frame.hpp"
#include <algorithm>
#include <optional>
#include <cassert>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace omg::scene_detail {
struct Uniforms {
    glm::mat4 camera, lightProjection;
    glm::vec4 eye, lightDirection, sunColor, settings, fog, sky, blendSphere;
    Atmosphere atmosphere;
    LocalLight lights[16];
    LightVolume volumes[16];
    glm::vec4 optics, scatter, adaptation, lens;
    glm::vec4 transport, temporal, reprojection;
    glm::mat4 previousVP, inverseVP;
};
struct ObjectData {
    glm::mat4 model;
    glm::vec4 baseMetal, emissiveRough, factors;
    glm::uvec4 climate;
};
static_assert(offsetof(Uniforms, atmosphere) == 240 && sizeof(Atmosphere) == 128 &&
              offsetof(Atmosphere, moonDirection) == 0 && offsetof(Atmosphere, cloudParams) == 16 &&
              offsetof(Atmosphere, windPlanet) == 32 && offsetof(Atmosphere, weatherSurface) == 48 &&
              offsetof(Atmosphere, fogLightning) == 64 && offsetof(Atmosphere, weatherMotion) == 80 &&
              offsetof(Atmosphere, starBasis) == 96 && offsetof(Atmosphere, cockpitWeather) == 112);
static_assert(offsetof(Uniforms, lights) == 368 && sizeof(LocalLight) == 64);
static_assert(offsetof(Uniforms, volumes) == 1392 && sizeof(LightVolume) == 208 &&
              offsetof(LightVolume, heights) == 112 && offsetof(LightVolume, doorway) == 144 &&
              offsetof(LightVolume, leaf) == 160 && offsetof(LightVolume, reveal) == 176 &&
              offsetof(LightVolume, adjacent) == 192 && offsetof(Uniforms, optics) == 4720 && offsetof(Uniforms, transport) == 4784 &&
              offsetof(Uniforms, previousVP) == 4832 && offsetof(Uniforms, inverseVP) == 4896 &&
              sizeof(Uniforms) == 4960);
static_assert(sizeof(ObjectData) == 128 && offsetof(ObjectData, climate) == 112);
// The legacy path keeps its full-precision tile weight. For custom materials,
// a negative exact integer holds 3 presence bits, UNORM8 weight and UNORM13 cutoff.
inline float textureFactors(const Material &m) {
    if (m.model != Material::Model::Pbr && !m.textured() && m.alphaCutoff == 0.f)
        return m.albedoWeight;
    const unsigned flags = (m.albedoMap ? 1u : 0u) | (m.normalMap ? 2u : 0u) | (m.ormMap ? 4u : 0u);
    if (m.model == Material::Model::Pbr) {
        // Above the legacy tile range. Encode an exact integer below 2^24:
        // three map bits, BLEND, then opacity and cutoff in thousandths.
        auto milli = [](float x) { return unsigned(std::round(x * 1000.f)); };
        const auto cutoff = m.alphaCutoff > 0 ? std::max(1u, milli(m.alphaCutoff)) : 0u;
        return 2.f + float(flags | (unsigned(m.alphaBlend) << 3) |
                           (milli(m.opacity) << 4) | (cutoff << 14));
    }
    const auto weight = m.albedoMap && m.albedoWeight == 0.f ? 1.f : m.albedoWeight;
    const unsigned cutoff = m.alphaCutoff > 0.f ? std::max(1u, unsigned(std::round(m.alphaCutoff * 8191))) : 0;
    return -float((flags << 21) | (unsigned(std::round(weight * 255)) << 13) | cutoff);
}

// Validate the immutable mesh to palette association before recording either pass.
inline void validateSkin(const Draw &draw, std::size_t matrices) {
    if (draw.jointCount != draw.mesh->jointCount ||
        (draw.jointCount == 0 && draw.jointOffset != 0) ||
        std::uint64_t(draw.jointOffset) + draw.jointCount > matrices)
        throw std::invalid_argument("draw outside skin palette");
}

inline ObjectData objectData(const Draw &draw) {
    const auto &m = draw.material;
    auto packed = draw.material.model == Material::Model::Pbr ? 0.f : draw.debugLevel;
    if (!draw.coverage.full()) {
        // Two 11-bit cutoffs and a 2-bit region are exact in float.
        // Stay within Vulkan's minimum 128 push constant bytes.
        auto cutoff = [](float x) { return uint32_t(std::round(x * 2047.f)); };
        packed = -float((uint32_t(draw.coverage.region) << 22) |
                        (cutoff(draw.coverage.lower) << 11) | cutoff(draw.coverage.upper));
    }
    // Skinned vertices use the two leading terrain-climate lanes.
    const auto parameters = draw.jointCount ? glm::uvec4(draw.jointOffset, draw.jointCount, 0, 0) : draw.climate;
    return {draw.model,
            {m.baseColor, m.metallic},
            {m.emissive, m.roughness},
            {m.ao, m.normalScale, textureFactors(m), packed}, parameters};
}

inline ObjectData opticalData(PassId pass, unsigned width, unsigned height, bool historyValid) {
    ObjectData data{};
    data.baseMetal = {1.f / float(opticalExtent(pass, width)), 1.f / float(opticalExtent(pass, height)),
                      float(opticalIndex(pass)), float(historyValid)};
    return data;
}

inline Uniforms sceneUniforms(const Frame &frame) {
    const auto &o = frame.optics();
    Uniforms u{
        frame.viewProjection,
        frame.light.shadowViewProjection,
        {frame.reverseNear > 0 ? frame.materialOrigin : frame.eyeWorld, frame.shadows ? frame.shadowStrength : 0.f},
        {frame.light.direction, frame.light.intensity},
        {frame.light.color, frame.altitude},
        {frame.exposure, float(frame.lights.size()),
         frame.orthographic ? 1.f : -frame.equidistantHalfAngle,
         frame.reverseNear}, frame.fog, frame.sky, frame.blendSphere, frame.atmosphere,
        {}, {},
        {float(o.shadowTaps), float(o.gtao), float(o.contact), float(o.multiBounce)},
        {o.bloom, o.streak, o.threshold, o.knee},
        {o.minEV, o.maxEV, o.contractRate, o.expandRate},
        {o.vignette, float(o.grade), float(o.autoExposure),
         o.instant || frame.resetExposure ? -1.f : frame.opticalSeconds},
        {float(o.clearcoat), float(o.specAA), float(o.ssr), float(o.volumetrics)},
        {}, {}, {}, {}};
    std::ranges::copy(frame.lights, u.lights);
    std::ranges::copy(frame.volumes, u.volumes);
    return u;
}
// Eight-frame centered Halton(2,3). Index zero is the first nonzero sample.
constexpr glm::vec2 halton(unsigned phase) {
    auto radical = [phase](unsigned base) {
        float value = 0, power = 1;
        for (auto i = 1 + phase % 8; i; i /= base) {
            power /= float(base);
            value += power * float(i % base);
        }
        return value - .5f;
    };
    return {radical(2), radical(3)};
}

class TemporalState {
    struct Previous {
        glm::mat4 view, jittered;
        glm::dvec3 origin;
        glm::vec3 eye;
        unsigned width, height;
        bool reverse, walking;
        OpticalSettings settings;
    };
    struct Part {
        glm::mat4 model;
        std::uint64_t generation{};
    };
    std::optional<Previous> last;
    std::vector<Part> parts;
    std::uint64_t generation{};
    unsigned phase{};
    bool reuse{};
    glm::vec3 originDelta{};
    Uniforms scene{};

  public:
    void reset() { last.reset(); }
    void begin(const Frame &frame, unsigned width, unsigned height) {
        ++generation;
        const auto &settings = frame.optics();
        const bool enabled = settings.taa && !settings.instant;
        const bool reverse = frame.reverseNear > 0;
        const auto origin = reverse ? frame.renderOrigin : glm::dvec3{};
        auto direction = [](glm::mat4 view) { return glm::vec3(glm::transpose(view)[3]); };
        reuse = enabled && last && !frame.resetExposure && last->settings == settings &&
                last->reverse == reverse && last->walking == frame.depthPost() &&
                last->width == width && last->height == height &&
                glm::distance(origin, last->origin) < 8. && glm::distance(frame.eyeWorld,last->eye) < 8.f &&
                glm::distance(direction(frame.viewProjection),direction(last->view)) < .28f;
        if (!reuse) phase = 0;
        scene = sceneUniforms(frame);
        const glm::vec2 texel(1.f/width,1.f/height);
        const auto offset = enabled ? 2.f * halton(phase) * texel : glm::vec2(0.f);
        auto &vp = scene.camera;
        for (unsigned i=0; i!=4; ++i) {
            vp[i].x += offset.x * vp[i].w;
            vp[i].y += offset.y * vp[i].w;
        }
        scene.temporal = {texel, enabled ? float(phase) : -1.f, float(useTransport(settings))};
        scene.reprojection = {offset, float(reuse), settings.historyWeight};
        originDelta = reuse ? glm::vec3(origin-last->origin) : glm::vec3{};
        scene.previousVP = reuse ? glm::translate(last->jittered, originDelta) : vp;
        scene.inverseVP = glm::inverse(vp);
        last = Previous{frame.viewProjection,vp,origin,frame.eyeWorld,width,height,reverse,frame.depthPost(),settings};
        phase = (phase + 1) % 8;
    }
    const Uniforms &uniforms(const Frame &) const { return scene; }
    ObjectData post(PassId pass, unsigned w, unsigned h, bool exposure) const {
        return opticalData(pass,w,h,exposure);
    }
    ObjectData object(const Draw &draw) {
        auto data = objectData(draw);
        if (!draw.motionId) return data;
        assert(!draw.jointCount && !draw.instances && draw.climate == glm::uvec4(0));
        if (parts.size() <= draw.motionId) parts.resize(draw.motionId + 1);
        auto &old = parts[draw.motionId];
        if (reuse && old.generation + 1 == generation) {
            // Affine bottom row is implicit. Use it for the previous pivot in
            // the current chart and mark the rigid rotation in the climate lanes.
            const auto pivot = glm::vec3(old.model[3]) - originDelta;
            const auto q = glm::normalize(glm::quat_cast(glm::mat3(old.model) * glm::inverse(glm::mat3(draw.model))));
            data.climate = glm::floatBitsToUint(glm::vec4(q.x,q.y,q.z,q.w));
            for (unsigned i=0; i!=3; ++i) data.model[i].w = pivot[i];
            data.model[3].w = 2.f;
        }
        old = {draw.model, generation};
        return data;
    }
};
} // namespace omg::scene_detail
