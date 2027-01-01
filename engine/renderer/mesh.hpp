#pragma once
#include "engine/geometry/mesh.hpp"
#include "engine/renderer/visibility.hpp"
#include <cstddef>

namespace omg {
// Vertex bindings shared by the Vulkan and DX12 pipelines.
static_assert(sizeof(Vertex) == 68 && offsetof(Vertex, position) == 0 && offsetof(Vertex, normal) == 12 &&
              offsetof(Vertex, albedo) == 24 && offsetof(Vertex, metalRough) == 36 &&
              offsetof(Vertex, uv) == 44 && offsetof(Vertex, tangent) == 52);
static_assert(sizeof(SkinVertex) == 24 && offsetof(SkinVertex, joints) == 0 && offsetof(SkinVertex, weights) == 8);
} // namespace omg
