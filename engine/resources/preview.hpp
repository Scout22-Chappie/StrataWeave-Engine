#pragma once

#include "engine/resources/gltf_scene.hpp"
#include <filesystem>
#include <span>
#include <string_view>

namespace omg::asset {
// Synchronously write a PNG from the current pose. Uses the selected scene's
// first camera in depth-first order, or fits the geometry when none is present.
// Passes: frame, depth, normal, object_id (node index + 1 in little-endian RGB).
void renderPreview(const SceneAsset &, const std::filesystem::path &output, std::string_view pass = "frame",
                   unsigned width = 512, unsigned height = 512, unsigned scene = none);
// Render an explicit selection (e.g. prefab LOD). Cameras and lights still come from scene.
void renderPreview(const SceneAsset &, std::span<const Instance>, const std::filesystem::path &output,
                   std::string_view pass = "frame", unsigned width = 512, unsigned height = 512,
                   unsigned scene = none);
} // namespace omg::asset
