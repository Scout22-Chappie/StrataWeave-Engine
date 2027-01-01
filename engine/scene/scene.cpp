#include "engine/scene/scene.hpp"

#include <algorithm>
#include <cmath>
#include <type_traits>
#include <utility>
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <stdexcept>

namespace omg {
namespace {
glm::mat4 relativeTo(glm::dmat4 world, glm::dvec3 origin) {
    world[3] -= glm::dvec4(origin, 0);
    return glm::mat4(world);
}

template <class V> bool finiteVector(const V &v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

void validateComponent(const Transform &v) {
    const auto q = glm::dquat(v.rotation);
    if (!finiteVector(v.position) || !finiteVector(v.scale) || !finiteVector(q) ||
        !std::isfinite(q.w) || !(glm::dot(q, q) > 0))
        throw std::invalid_argument("invalid transform");
}
void validateComponent(const SceneName &v) {
    if (v.value.contains('\0'))
        throw std::invalid_argument("invalid scene name");
}
void validateComponent(const Velocity &v) {
    if (!finiteVector(v.metersPerSecond))
        throw std::invalid_argument("invalid velocity");
}
void validateComponent(const Camera &v) {
    if ((v.mode != Projection::Perspective && v.mode != Projection::Orthographic) ||
        !std::isfinite(v.verticalFov) || !std::isfinite(v.orthographicHeight))
        throw std::invalid_argument("invalid camera");
    v.projection(1);
}
void validateComponent(const MeshRenderer &v) {
    if (v.mesh.empty() || v.mesh.contains('\0') ||
        std::ranges::any_of(v.materials, [](const auto &s) { return s.contains('\0'); }) ||
        !std::ranges::all_of(v.weights, [](float w) { return std::isfinite(w); }))
        throw std::invalid_argument("invalid mesh binding");
}
void validateComponent(const SkinnedMeshRenderer &v) {
    if (v.skin.empty() || v.skin.contains('\0'))
        throw std::invalid_argument("empty skin binding");
}
void validateComponent(const SceneLight &v) {
    if (v.kind < SceneLight::Kind::directional || v.kind > SceneLight::Kind::spot ||
        !finiteVector(v.color) || glm::any(glm::lessThan(v.color, glm::vec3(0))) ||
        !std::isfinite(v.intensity) || !std::isfinite(v.range) || v.intensity < 0 || v.range < 0 ||
        !(0 <= v.innerCone && v.innerCone < v.outerCone && v.outerCone <= glm::half_pi<float>()))
        throw std::invalid_argument("invalid scene light");
}
void validateComponent(const SceneCollider &v) {
    if (v.shape.empty() || v.shape.contains('\0'))
        throw std::invalid_argument("empty collider binding");
}
void validateComponent(const SceneBody &v) {
    if (v.motion < SceneBody::Motion::fixed || v.motion > SceneBody::Motion::dynamic ||
        !std::isfinite(v.mass) || v.mass < 0 || (v.motion == SceneBody::Motion::dynamic && v.mass == 0))
        throw std::invalid_argument("invalid scene body");
}
void validateComponent(const SceneAnimation &v) {
    if (v.clip.empty() || v.clip.contains('\0') || !std::isfinite(v.seconds) || !std::isfinite(v.speed))
        throw std::invalid_argument("invalid animation binding");
}

template <class Node, class F> void components(Node &node, F &&visit) {
    visit(node.name);
    visit(node.velocity);
    visit(node.camera);
    visit(node.mesh);
    visit(node.skin);
    visit(node.light);
    visit(node.collider);
    visit(node.body);
    visit(node.animation);
}
} // namespace

glm::dmat4 Transform::localMatrix() const {
    validateComponent(*this);
    const auto translation = glm::translate(glm::dmat4(1), position);
    return glm::scale(translation * glm::mat4_cast(glm::normalize(glm::dquat(rotation))), glm::dvec3(scale));
}

glm::mat4 Transform::matrix(glm::dvec3 origin) const {
    return relativeTo(localMatrix(), origin);
}

glm::mat4 Camera::projection(float aspect) const {
    if (!std::isfinite(aspect) || aspect <= 0 || !(nearPlane > 0 && farPlane > nearPlane) ||
        !std::isfinite(farPlane))
        throw std::invalid_argument("invalid camera frustum");
    glm::mat4 result;
    if (mode == Projection::Perspective) {
        if (!(verticalFov > 0 && verticalFov < glm::pi<float>()))
            throw std::invalid_argument("invalid camera field of view");
        result = glm::perspectiveRH_ZO(verticalFov, aspect, nearPlane, farPlane);
    } else {
        const float height = orthographicHeight * .5f;
        const float width = height * aspect;
        if (!(height > 0 && width > 0 && std::isfinite(width)))
            throw std::invalid_argument("invalid orthographic extent");
        result = glm::orthoRH_ZO(-width, width, -height, height, nearPlane, farPlane);
    }
    result[1][1] *= -1;
    return result;
}

Entity Scene::create(Transform initial) {
    const auto entity = registry_.create();
    registry_.add<Transform>(entity, initial);
    return entity;
}

Entity Scene::createCamera(glm::dvec3 eye, glm::dvec3 target) {
    const auto delta = target - eye;
    const double length = glm::length(delta);
    if (!std::isfinite(length) || length == 0)
        throw std::invalid_argument("invalid camera direction");
    const auto direction = glm::vec3(delta / length);
    const auto up = std::abs(direction.y) > 0.999f ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0);
    const auto entity = create({eye, glm::quatLookAtRH(direction, up), glm::vec3(1)});
    registry_.add<Camera>(entity);
    return entity;
}

Transform &Scene::transform(Entity entity) {
    return const_cast<Transform &>(std::as_const(*this).transform(entity));
}

const Transform &Scene::transform(Entity entity) const {
    auto *value = registry_.get<Transform>(entity);
    if (!value)
        throw std::out_of_range("missing transform");
    return *value;
}

Scene::Node &Scene::node(Entity entity) const {
    if (!registry_.alive(entity))
        throw std::out_of_range("expired entity");
    if (nodes_.size() <= entity.slot)
        nodes_.resize(static_cast<std::size_t>(entity.slot) + 1);
    Node &entry = nodes_[entity.slot];
    if (entry.entity != entity) {
        entry = {};
        entry.entity = entity;
    }
    return entry;
}

Entity Scene::parent(Entity child) const {
    auto &entry = node(child);
    if (entry.parent != Entity{} && !registry_.get<Transform>(entry.parent)) {
        entry.parent = {};
        entry.dirty = true;
    }
    return entry.parent;
}

void Scene::setParent(Entity child, Entity next) {
    if (!registry_.get<Transform>(child) || (next != Entity{} && !registry_.get<Transform>(next)))
        throw std::out_of_range("missing transform");
    if (parent(child) == next)
        return;
    for (auto ancestor = next; ancestor != Entity{}; ancestor = parent(ancestor)) {
        if (ancestor == child)
            throw std::invalid_argument("scene hierarchy cycle");
    }
    auto &entry = node(child);
    entry.parent = next;
    entry.dirty = true;
}

const Scene::Node &Scene::resolve(Entity entity) const {
    path_.clear();
    for (auto cursor = entity; registry_.get<Transform>(cursor); cursor = parent(cursor))
        path_.push_back(cursor);
    if (path_.empty())
        throw std::out_of_range("missing transform");

    const Node *ancestor = nullptr;
    for (auto it = path_.rbegin(); it != path_.rend(); ++it) {
        Node &entry = nodes_[it->slot];
        const auto &pose = *registry_.get<Transform>(*it);
        const auto parentRevision = ancestor ? ancestor->revision : 0;
        if (entry.dirty || entry.parentRevision != parentRevision || entry.local != pose) {
            const auto local = pose.localMatrix();
            const auto orientation = glm::normalize(glm::dquat(pose.rotation));
            entry.world = ancestor ? ancestor->world * local : local;
            entry.orientation = ancestor ? glm::normalize(ancestor->orientation * orientation) : orientation;
            entry.local = pose;
            entry.parentRevision = parentRevision;
            entry.dirty = false;
            ++entry.revision;
        }
        ancestor = &entry;
    }
    return *ancestor;
}

glm::dmat4 Scene::worldMatrix64(Entity entity) const {
    return resolve(entity).world;
}

void Scene::setWorldPosition(Entity entity, glm::dvec3 position) {
    const auto ancestor = parent(entity);
    if (ancestor != Entity{}) {
        const auto &world = resolve(ancestor).world;
        const glm::dmat3 linear(world);
        if (glm::determinant(linear) == 0)
            throw std::invalid_argument("singular parent transform");
        position = glm::inverse(linear) * (position - glm::dvec3(world[3]));
    }
    if (!finiteVector(position))
        throw std::invalid_argument("invalid world position");
    transform(entity).position = position;
}

std::vector<Entity> Scene::children(Entity owner) const {
    if (owner != Entity{} && !registry_.alive(owner))
        throw std::out_of_range("expired parent");
    std::vector<Entity> result;
    registry_.each<>([&](Entity e) {
        if (parent(e) == owner)
            result.push_back(e);
    });
    return result;
}

std::vector<Entity> Scene::subtree(Entity root) const {
    if (root == Entity{}) {
        std::vector<Entity> all;
        registry_.each<>([&](Entity e) { all.push_back(e); });
        return all;
    }
    if (!registry_.alive(root))
        throw std::out_of_range("expired subtree root");

    // Structural edits can also come through entities(). Build a temporary
    // adjacency list from live handles, not a second persistent hierarchy.
    struct Links { Entity first, next; };
    std::vector<Links> links;
    registry_.each<>([&](Entity e) {
        const Entity p = parent(e);
        if (links.size() <= e.slot)
            links.resize(std::size_t(e.slot) + 1);
        if (p != Entity{}) {
            if (links.size() <= p.slot)
                links.resize(std::size_t(p.slot) + 1);
            links[e.slot].next = std::exchange(links[p.slot].first, e);
        }
    });
    std::vector<Entity> result{root};
    for (std::size_t i = 0; i < result.size(); ++i) {
        const auto start = result.size();
        for (auto e = links[result[i].slot].first; e != Entity{}; e = links[e.slot].next)
            result.push_back(e);
        std::reverse(result.begin() + start, result.end());
    }
    return result;
}

bool Scene::destroyTree(Entity root) {
    if (!registry_.alive(root))
        return false;
    const auto entities = subtree(root);
    for (auto it = entities.rbegin(); it != entities.rend(); ++it)
        registry_.destroy(*it);
    return true;
}

ScenePrefab Scene::capture(Entity root) const {
    const auto entities = subtree(root);
    ScenePrefab result;
    result.nodes.resize(entities.size());
    std::vector<std::size_t> index;
    for (std::size_t i = 0; i < entities.size(); ++i) {
        const auto slot = entities[i].slot;
        if (slot >= index.size())
            index.resize(std::size_t(slot) + 1);
        index[slot] = i;
    }
    for (std::size_t i = 0; i < entities.size(); ++i) {
        const Entity e = entities[i];
        auto &out = result.nodes[i];
        out.transform = transform(e);
        if (auto p = parent(e); e != root && p != Entity{})
            out.parent = index[p.slot];
        components(out, [&]<class C>(std::optional<C> &component) {
            if (auto *value = registry_.get<C>(e))
                component = *value;
        });
    }
    return result;
}

void ScenePrefab::validate() const {
    // Parents need not precede children (e.g. recycled slots). Check each
    // edge once without using the C++ stack, even for deeply nested files.
    enum class Mark : unsigned char { unseen, active, done };
    std::vector<Mark> marks(nodes.size());
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const auto &n = nodes[i];
        validateComponent(n.transform);
        components(n, [](const auto &v) {
            if (v)
                validateComponent(*v);
        });
        if (n.skin && !n.mesh)
            throw std::invalid_argument("skin requires a mesh");
        std::optional<std::size_t> cursor = i;
        while (cursor) {
            if (*cursor >= nodes.size())
                throw std::out_of_range("invalid prefab parent");
            auto &mark = marks[*cursor];
            if (mark == Mark::done)
                break;
            if (mark == Mark::active)
                throw std::invalid_argument("prefab hierarchy cycle");
            mark = Mark::active;
            cursor = nodes[*cursor].parent;
        }
        for (cursor = i; cursor && marks[*cursor] == Mark::active; cursor = nodes[*cursor].parent)
            marks[*cursor] = Mark::done;
    }
}

std::vector<Entity> Scene::instantiate(const ScenePrefab &prefab, Entity owner,
                                       std::span<const PrefabOverride> overrides) {
    if (owner != Entity{})
        transform(owner);
    prefab.validate();
    std::vector<Entity> instance;
    instance.reserve(prefab.nodes.size());
    try {
        for (const auto &src : prefab.nodes) {
            const auto e = create(src.transform);
            instance.push_back(e);
            components(src, [&]<class C>(const std::optional<C> &value) {
                if (value)
                    registry_.add<C>(e, *value);
            });
        }
        for (std::size_t i = 0; i < instance.size(); ++i) {
            const auto p = prefab.nodes[i].parent;
            node(instance[i]).parent = p ? instance[*p] : owner;
        }
        for (const auto &patch : overrides) {
            const auto e = instance.at(patch.node);
            std::visit([&]<class C>(const C &value) {
                if constexpr (std::is_same_v<C, MaterialOverride>) {
                    auto *mesh = registry_.get<MeshRenderer>(e);
                    if (!mesh)
                        throw std::invalid_argument("material requires a mesh");
                    if (value.material.contains('\0'))
                        throw std::invalid_argument("invalid material key");
                    mesh->materials.at(value.slot) = value.material;
                } else {
                    validateComponent(value);
                    registry_.add<C>(e, value);
                }
            }, patch.value);
        }
        for (const auto &patch : overrides) {
            const auto e = instance[patch.node];
            if (registry_.has<SkinnedMeshRenderer>(e) && !registry_.has<MeshRenderer>(e))
                throw std::invalid_argument("skin requires a mesh");
        }
    } catch (...) {
        for (auto e : instance)
            registry_.destroy(e);
        throw;
    }
    return instance;
}

glm::mat4 Scene::worldMatrix(Entity entity, glm::dvec3 origin) const {
    return relativeTo(resolve(entity).world, origin);
}

glm::mat4 Scene::cameraView(Entity entity, glm::dvec3 origin) const {
    if (!registry_.get<Camera>(entity))
        throw std::out_of_range("missing camera");
    const auto &pose = resolve(entity);
    const auto rotation = glm::mat4_cast(glm::quat(glm::conjugate(pose.orientation)));
    return glm::translate(rotation, -glm::vec3(glm::dvec3(pose.world[3]) - origin));
}

glm::mat4 Scene::cameraViewProjection(Entity entity, float aspect, glm::dvec3 origin) const {
    const auto *camera = registry_.get<Camera>(entity);
    if (!camera)
        throw std::out_of_range("missing camera");
    return camera->projection(aspect) * cameraView(entity, origin);
}

void Scene::step(double seconds) {
    if (!std::isfinite(seconds) || seconds < 0)
        throw std::invalid_argument("invalid timestep");
    registry_.each<Transform, Velocity>([seconds](Entity, Transform &t, const Velocity &velocity) {
        t.position += velocity.metersPerSecond * seconds;
    });
    registry_.each<SceneAnimation>([seconds](Entity, SceneAnimation &animation) {
        if (animation.playing)
            animation.seconds += animation.speed * seconds;
    });
}

std::vector<Entity> Scene::within(glm::dvec3 center, double radius) {
    if (!std::isfinite(radius) || radius < 0)
        throw std::invalid_argument("invalid search radius");
    std::vector<Entity> result;
    registry_.each<Transform>([&](Entity entity, const Transform &) {
        const auto delta = glm::dvec3(resolve(entity).world[3]) - center;
        if (std::hypot(delta.x, delta.y, delta.z) <= radius)
            result.push_back(entity);
    });
    return result;
}

SceneId SceneManager::create() {
    auto id = scenes_.emplace();
    try {
        if (active_ == SceneId{})
            activate(id);
    } catch (...) {
        scenes_.erase(id);
        throw;
    }
    return id;
}

bool SceneManager::activate(SceneId scene) {
    if (!scenes_.get(scene))
        return false;
    if (active_ == scene)
        return true;
    if (events_.observed())
        events_.post({active_, scene});
    active_ = scene;
    return true;
}

bool SceneManager::destroy(SceneId scene) {
    if (!scenes_.get(scene))
        return false;
    if (scene == active_) {
        if (events_.observed())
            events_.post({scene, {}});
        active_ = {};
    }
    scenes_.erase(scene);
    return true;
}
} // namespace omg
