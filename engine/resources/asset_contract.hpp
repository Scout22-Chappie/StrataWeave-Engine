#pragma once
#include "engine/resources/gltf_scene.hpp"
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace omg::asset {
struct Lod {
    float distance; // Inclusive threshold, metres from the instance.
    unsigned scene;
};
struct Attachment {
    std::string name;
    unsigned node{none}; // none attaches to the prefab root
    glm::mat4 local{1};
    glm::mat4 world(const SceneAsset&, const glm::mat4& root = glm::mat4(1)) const;
};
struct ColliderAsset : Attachment {
    std::string type; // box, sphere, capsule, convex_hull or triangle_mesh
    glm::vec3 halfExtents{};
    float radius{}, height{}; // capsule height excludes the two hemispheres
    unsigned mesh{none};
};
struct PrefabPhysics {
    std::string motion{"static"};
    float density{1}, friction{.5f}, restitution{};
    unsigned group{1}, mask{~0u};
    bool trigger{};
};
struct AssetBudgets {
    std::uint64_t vertices{UINT64_MAX}, triangles{UINT64_MAX}, drawnTriangles{UINT64_MAX},
                  instances{UINT64_MAX}, nodes{UINT64_MAX}, textureBytes{UINT64_MAX},
                  geometryBytes{UINT64_MAX};
};
struct PrefabAsset {
    std::string assetId, assetType, customProperties; // UTF-8, properties are JSON
    SceneAsset scene;
    unsigned sceneIndex{};
    std::vector<Lod> lods;
    std::vector<Attachment> sockets, anchors;
    std::vector<ColliderAsset> colliders;
    PrefabPhysics physics;
    std::vector<glm::mat4> instances{glm::mat4(1)}; // prefab roots, not expanded mesh instances
    std::vector<std::string> requiredFeatures, optionalFeatures;
    AssetBudgets budgets;
    unsigned selectScene(float distance) const;
};
// Sidecar metadata is opt-in: pass the .swasset.json itself, not its source.
PrefabAsset loadPrefab(const std::filesystem::path&);
std::vector<Instance> instantiatePrefab(const PrefabAsset&, float distance = 0);

struct AssetInspection {
    std::string assetId, assetType;
    std::filesystem::path source;
    unsigned scene{};
    std::uint64_t scenes{}, nodes{}, meshes{}, primitives{}, materials{}, skins{}, animations{},
                  cameras{}, lights{}, morphTargets{}, vertices{}, triangles{}, geometryBytes{},
                  textures{}, textureBytes{}, instances{}, drawnTriangles{}, lods{}, sockets{},
                  anchors{}, colliders{}, roots{};
    std::optional<Bounds> bounds;
    std::vector<std::filesystem::path> dependencies;
    std::vector<Compatibility> report;
};
struct AssetValidation {
    bool valid{};
    std::string error;
    AssetInspection inspection;
};
AssetInspection inspectAsset(const PrefabAsset&, float distance = 0);
AssetInspection inspectAsset(const std::filesystem::path&, float distance = 0);
AssetValidation validateAsset(const std::filesystem::path&, float distance = 0);
std::string capabilitiesJson(); // JSON manifest specialized for the linked importer
} // namespace omg::asset
