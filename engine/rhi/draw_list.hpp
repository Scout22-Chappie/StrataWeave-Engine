#pragma once
#include "engine/rhi/scene_data.hpp"

namespace omg::scene_detail {
// Prepared once behind the submission fence. Indices refer to the caller's
// immutable frame, never to temporary copies of Draw or its resource leases.
class DrawList {
    struct Item {
        std::size_t draw;
        std::uint32_t first;
        float depth;
    };
    std::vector<Item> transparent;
    std::vector<glm::mat4> transforms;

    static bool sorted(const Draw &d) { return d.material.blended() || d.strandFringe; }
    static bool active(const Draw &d, const Frame &f) { return d.visible || (d.castsShadow && f.shadows); }

  public:
    std::span<const glm::mat4> instances() const { return transforms; }

    void prepare(const Frame &frame) {
        if (frame.depthPost() && frame.reverseNear > 0)
            throw std::invalid_argument("depth post requires standard projection");
        if (frame.lights.size() > 16 || (!frame.volumes.empty() && frame.volumes.size() != frame.lights.size()))
            throw std::invalid_argument("invalid light or volume count");
#ifdef SW_CORE_ONLY
        if (frame.depthPost() || frame.atmosphere.windPlanet.w != 0 || frame.fog.w != 0)
            throw std::invalid_argument("world effects disabled in this graphics build");
#endif
        transparent.clear();
        transforms.clear();
        transforms.emplace_back(1.f); // First instance zero denotes no local transform.
        for (std::size_t i = 0; i < frame.draws.size(); ++i) {
            const auto &d = frame.draws[i];
            if (!active(d, frame)) continue;
            const auto &m = d.material;
            m.validate();
#ifdef SW_CORE_ONLY
            if (m.model != Material::Model::Pbr)
                throw std::invalid_argument("world effects disabled: use Material::Model::Pbr");
#endif
            if ((frame.reverseNear > 0 && (m.model == Material::Model::Weather || m.model == Material::Model::Interior)) ||
                (m.blended() && d.castsShadow) ||
                (d.strandFringe && (m.model != Material::Model::Standard || !m.alphaCutoff)))
                throw std::invalid_argument("unsupported material pass");
            if (!(d.coverage.lower >= 0 && d.coverage.lower <= d.coverage.upper && d.coverage.upper <= 1) ||
                (d.coverage.region != Coverage::Region::Everywhere &&
                 !(frame.blendSphere.w > 0 && std::isfinite(glm::length(frame.blendSphere)))))
                throw std::invalid_argument("invalid coverage");
            if (!d.mesh || !d.count || d.count % 3 || std::uint64_t(d.first) + d.count > d.mesh->indices.size())
                throw std::invalid_argument("draw outside mesh");
            validateSkin(d, frame.joints.size());
            if (d.motionId && (d.jointCount || d.instances || d.climate != glm::uvec4(0)))
                throw std::invalid_argument("motion history requires one rigid transform");
            const auto first = static_cast<std::uint32_t>(transforms.size());
            if (d.instances) {
                const auto &models = *d.instances;
                if (models.empty() || models.size() > (1u << 20) - first)
                    throw std::invalid_argument("invalid mesh instance batch");
                transforms.insert(transforms.end(), models.begin(), models.end());
            }
            if (!d.visible || !sorted(d)) continue;
            const auto &bounds = d.mesh->bounds;
            const glm::vec4 center((bounds.minimum + bounds.maximum) * .5f, 1.f);
            const auto clip = frame.viewProjection * d.model;
            // Clip W is linear camera depth even for infinite reversed Z.
            // Orthographic cameras have a constant W and increasing clip Z.
            auto add = [&](std::uint32_t base) {
                const auto p = clip * (base ? transforms[base] * center : center);
                const auto depth = frame.orthographic ? p.z : p.w;
                if (!std::isfinite(depth)) throw std::invalid_argument("non-finite transparency depth");
                transparent.push_back({i, base, depth});
            };
            if (!d.instances) add(0);
            else for (auto base = first; base < transforms.size(); ++base) add(base);
        }
        std::ranges::sort(transparent, [](Item a, Item b) {
            if (a.depth != b.depth) return a.depth > b.depth;
            if (a.draw != b.draw) return a.draw < b.draw;
            return a.first < b.first;
        });
    }

    template<class Issue> void each(const Frame &frame, bool shadow, Issue issue) const {
        if (shadow && !frame.shadows) return;
        std::uint32_t first = 1;
        for (const auto &d : frame.draws) {
            if (!active(d, frame)) continue;
            const auto count = d.instances ? static_cast<std::uint32_t>(d.instances->size()) : 1u;
            if (shadow ? d.castsShadow : d.visible && !sorted(d))
                issue(d, d.instances ? first : 0u, count);
            if (d.instances) first += count;
        }
        if (!shadow)
            for (auto item : transparent) issue(frame.draws[item.draw], item.first, 1u);
    }
};
} // namespace omg::scene_detail
