#pragma once

#include "engine/ecs/registry.hpp"
#include "engine/core/event_dispatcher.hpp"
#include "engine/core/events.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace omg {
struct Transform {
    glm::dvec3 position{};
    glm::quat rotation{1, 0, 0, 0};
    glm::vec3 scale{1};
    glm::dmat4 localMatrix() const;
    glm::mat4 matrix(glm::dvec3 origin = {}) const;
    bool operator==(const Transform &) const = default;
};
struct Velocity {
    glm::dvec3 metersPerSecond{};
};
enum class Projection { Perspective, Orthographic };
struct Camera {
    float verticalFov{glm::radians(52.0f)};
    float nearPlane{0.1f};
    float farPlane{1000.0f};
    Projection mode{Projection::Perspective};
    float orthographicHeight{10.f};
    glm::mat4 projection(float aspect) const;
};

// Asset keys, not pointers into a renderer, animation player or physics world.
struct SceneName { std::string value; };
struct MeshRenderer {
    std::string mesh;
    std::vector<std::string> materials;
    std::vector<float> weights;
};
struct SkinnedMeshRenderer { std::string skin; };
struct SceneLight {
    enum class Kind { directional, point, spot };
    Kind kind{Kind::point};
    glm::vec3 color{1};
    float intensity{1}, range{}, innerCone{}, outerCone{glm::quarter_pi<float>()};
};
struct SceneCollider {
    std::string shape;
    bool trigger{};
    std::uint32_t layer{1}, mask{0xffffffffu};
};
struct SceneBody {
    enum class Motion { fixed, kinematic, dynamic };
    Motion motion{Motion::fixed};
    float mass{1};
};
struct SceneAnimation {
    std::string clip;
    double seconds{}, speed{1};
    bool playing{true};
};

using SceneRegistry = Registry<Transform, Velocity, Camera, SceneName, MeshRenderer,
                               SkinnedMeshRenderer, SceneLight, SceneCollider, SceneBody, SceneAnimation>;

struct ScenePrefab {
    struct Node {
        // Index in nodes; no parent means an instance root.
        std::optional<std::size_t> parent;
        Transform transform;
        std::optional<SceneName> name;
        std::optional<Velocity> velocity;
        std::optional<Camera> camera;
        std::optional<MeshRenderer> mesh;
        std::optional<SkinnedMeshRenderer> skin;
        std::optional<SceneLight> light;
        std::optional<SceneCollider> collider;
        std::optional<SceneBody> body;
        std::optional<SceneAnimation> animation;
    };
    std::vector<Node> nodes;
    void validate() const;
    void save(const std::filesystem::path &path) const;
    static ScenePrefab load(const std::filesystem::path &path);
};

struct MaterialOverride {
    std::size_t slot;
    std::string material;
};
struct PrefabOverride {
    std::size_t node;
    std::variant<Transform, SceneName, Velocity, Camera, MeshRenderer, SkinnedMeshRenderer,
                 SceneLight, SceneCollider, SceneBody, SceneAnimation, MaterialOverride> value;
};

class Scene {
public:
    Entity create(Transform transform = {});
    Entity createCamera(glm::dvec3 eye, glm::dvec3 target);
    bool destroy(Entity entity) { return registry_.destroy(entity); }
    Transform &transform(Entity entity);
    const Transform &transform(Entity entity) const;
    glm::dmat4 worldMatrix64(Entity entity) const;
    void setWorldPosition(Entity entity, glm::dvec3 position);
    std::vector<Entity> children(Entity parent = {}) const;
    bool destroyTree(Entity root);
    ScenePrefab capture(Entity root = {}) const;
    std::vector<Entity> instantiate(const ScenePrefab &prefab, Entity parent = {},
                                    std::span<const PrefabOverride> overrides = {});
    void save(const std::filesystem::path &path) const;
    static std::unique_ptr<Scene> load(const std::filesystem::path &path);
    void setParent(Entity child, Entity parent = {});
    Entity parent(Entity child) const;
    glm::mat4 worldMatrix(Entity entity, glm::dvec3 origin = {}) const;
    glm::mat4 cameraView(Entity camera, glm::dvec3 origin = {}) const;
    glm::mat4 cameraViewProjection(Entity camera, float aspect, glm::dvec3 origin = {}) const;
    void step(double seconds);
    std::vector<Entity> within(glm::dvec3 center, double radius);
    SceneRegistry &entities() { return registry_; }
    const SceneRegistry &entities() const { return registry_; }

private:
    struct Node {
        Entity entity;
        Entity parent;
        Transform local{};
        glm::dmat4 world{1};
        glm::dquat orientation{1, 0, 0, 0};
        bool dirty{true};
        std::uint64_t revision{};
        std::uint64_t parentRevision{};
    };
    Node &node(Entity entity) const;
    const Node &resolve(Entity entity) const;
    std::vector<Entity> subtree(Entity root) const;
    SceneRegistry registry_;
    // Slot-indexed cache keyed by full entity identity. Queries run on the scene owner thread.
    mutable std::vector<Node> nodes_;
    mutable std::vector<Entity> path_;
};

struct SceneTag;
using SceneId = Handle<SceneTag>;

struct SceneEvent { SceneId previous, active; };

class SceneManager {
public:
    EventDispatcher<SceneEvent> &events() { return events_; }
    SceneId create();
    bool activate(SceneId scene);
    bool destroy(SceneId scene);
    Scene *get(SceneId scene) { return scenes_.get(scene); }
    Scene *active() { return scenes_.get(active_); }
    SceneId activeId() const { return active_; }

private:
    ResourceStore<Scene, SceneTag> scenes_;
    SceneId active_;
    EventDispatcher<SceneEvent> events_;
};
} // namespace omg
