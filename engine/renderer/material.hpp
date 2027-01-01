#pragma once

#include "engine/renderer/texture.hpp"
#include <cmath>
#include <memory>
#include <glm/glm.hpp>
#include <stdexcept>

namespace omg {
// Instance of the shared metallic-roughness shader. Colors are linear.
// The weights select the shared sRGB tile and tangent-space normal textures.
struct Material {
    glm::vec3 baseColor{1}, emissive{};
    float metallic{}, roughness{.5f}, ao{1}, normalScale{}, albedoWeight{};

    // Standard retains the original tagged mesh contract. Pbr always interprets
    // UV0 and vertex RGB literally, independent of any world-specific tags.
    enum class Model { Standard, Interior, Glass, Weather, Pbr };
    Model model{};

    std::shared_ptr<const TextureImage> albedoMap{}, normalMap{}, ormMap{}; // AO, roughness, metal, skin mask
    float alphaCutoff{};

    bool alphaBlend{};
    float opacity{1.f}; // Pbr MASK/BLEND: multiplied by base color texture alpha.

    bool blended() const { return alphaBlend || model == Model::Glass || model == Model::Weather; }
    bool textured() const { return albedoMap || normalMap || ormMap; }

    void validate() const {
        for (float x : {baseColor.x, baseColor.y, baseColor.z, metallic, roughness, ao, albedoWeight, alphaCutoff, opacity})
            if (!(x >= 0 && x <= 1))
                throw std::invalid_argument("material parameter outside [0,1]");
        for (float x : {emissive.x, emissive.y, emissive.z, normalScale})
            if (!(x >= 0 && std::isfinite(x)))
                throw std::invalid_argument("invalid emissive or normal scale");
        if ((model != Model::Pbr && (alphaBlend || opacity != 1.f)) || (alphaBlend && alphaCutoff > 0.f))
            throw std::invalid_argument("invalid alpha mode for material");
        if (model != Model::Pbr && model != Model::Standard && (alphaCutoff > 0 || (textured() && model != Model::Interior)))
            throw std::invalid_argument("unsupported material maps or cutout");
        if (model == Model::Interior && textured() &&
            (!albedoMap || !albedoMap->srgb || !normalMap || !ormMap ||
             albedoMap->width != normalMap->width || albedoMap->width != ormMap->width ||
             albedoMap->height != normalMap->height || albedoMap->height != ormMap->height))
            throw std::invalid_argument("interior requires matching sRGB, normal and ORM sheets");
        if (albedoMap) albedoMap->validate();
        if (normalMap) normalMap->validate();
        if (ormMap) ormMap->validate();
        if ((normalMap && normalMap->srgb) || (ormMap && ormMap->srgb))
            throw std::invalid_argument("normal and ORM textures require linear data");
    }
};
} // namespace omg
