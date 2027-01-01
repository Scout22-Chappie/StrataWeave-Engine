#pragma once
#include "engine/animation/clip.hpp"
#include "engine/geometry/mesh.hpp"
#include "engine/renderer/texture.hpp"
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace omg::asset {
inline constexpr unsigned none = ~0u;
struct Metadata {
    std::string name, extras, extensions; // JSON values, empty when absent
};
struct Compatibility {
    std::string feature, status, detail;
};
struct TextureBinding {
    unsigned texture{none}, uv{};
    glm::vec2 offset{}, scale{1};
    float rotation{};
    unsigned wrapS{10497}, wrapT{10497}, minFilter{}, magFilter{};
    std::shared_ptr<const TextureImage> image;
    glm::vec4 sample(glm::vec2 coordinates) const;
};
struct MaterialAsset : Metadata {
    glm::vec4 baseColor{1};
    glm::vec3 emissive{};
    float metallic{1}, roughness{1}, normalScale{1}, occlusionStrength{1}, alphaCutoff{.5f};
    std::string alphaMode{"OPAQUE"};
    bool doubleSided{}, unlit{};
    TextureBinding albedo, normal, metallicRoughness, occlusion, emission;
};
struct InfluenceSet {
    std::vector<glm::uvec4> joints;
    std::vector<glm::vec4> weights;
};
struct MorphTarget {
    std::vector<glm::vec3> positions, normals, tangents;
};
struct Primitive : Metadata {
    Mesh geometry;
    unsigned material{none};
    std::vector<glm::vec2> uv1;
    std::vector<float> alpha;
    std::vector<InfluenceSet> influences;
    std::vector<MorphTarget> targets;
};
struct MeshAsset : Metadata {
    std::vector<Primitive> primitives;
    std::vector<float> weights;
};
struct Skin : Metadata {
    unsigned skeleton{none};
    std::vector<unsigned> joints;
    std::vector<glm::mat4> inverseBindMatrices;
};
struct Node : Metadata {
    unsigned mesh{none}, skin{none}, camera{none}, light{none};
    std::vector<unsigned> children;
    glm::mat4 local{1}, world{1};
    std::vector<glm::mat4> instances;
    std::vector<float> weights;
};
struct Scene : Metadata { std::vector<unsigned> roots; };
struct Camera : Metadata {
    bool orthographic{};
    float nearPlane{}, farPlane{}, yfov{}, aspect{}, xmag{}, ymag{};
};
struct Light : Metadata {
    std::string type;
    glm::vec3 color{1};
    float intensity{1}, range{}, innerCone{}, outerCone{.78539816f};
};
struct SceneAsset : Metadata {
    std::filesystem::path source;
    std::vector<std::filesystem::path> dependencies;
    std::vector<Scene> scenes;
    unsigned defaultScene{};
    std::vector<Node> nodes;
    std::vector<MeshAsset> meshes;
    std::vector<MaterialAsset> materials;
    std::vector<Skin> skins;
    std::vector<Camera> cameras;
    std::vector<Light> lights;
    animation::Library library; // same node indices; parent, rest TRS and resolved morph weights
    std::vector<Compatibility> report;
};
struct Instance {
    unsigned node, mesh, skin;
    glm::mat4 world;
    Bounds bounds;
    bool mirrored;
    glm::mat4 root{1};
};
SceneAsset loadGltfScene(const std::filesystem::path&);
MeshAsset loadStaticMesh(const std::filesystem::path&, unsigned mesh = 0);
MeshAsset loadSkinnedMesh(const std::filesystem::path&, unsigned mesh = 0);
animation::Library loadAnimationLibrary(const std::filesystem::path&, unsigned skin = 0);
MaterialAsset loadMaterial(const std::filesystem::path&, unsigned material = 0);
std::vector<Instance> instantiateScene(const SceneAsset&, unsigned scene = none, glm::mat4 root = glm::mat4(1));
// Update a mutable scene copy, never the shared source. Rest pose is the base for each sample.
void evaluateScene(SceneAsset&, unsigned clip, float seconds);
// Deformed world-space vertex, including morphs, all joint sets and mirrored tangent sign.
Vertex worldVertex(const SceneAsset&, const Instance&, const Primitive&, unsigned vertex);
}
