#pragma once

#include "protocol.hpp"
#include "engine/physics/rigid_world.hpp"
#include "engine/resources/asset_contract.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <map>
#include <optional>

namespace agent {
namespace rigid = omg::physics::rigid;
namespace asset = omg::asset;
using omg::physics::Pose;
inline constexpr unsigned maxEntities = 4096, maxBodies = 64;

inline glm::dvec3 position(Json a) {
    check(length(a) == 3, "expected xyz");
    glm::dvec3 p;
    for (unsigned i = 0; i < 3; ++i) {
        auto x = item(a, i);
        scalar(x); // also check that the render representation is finite
        p[i] = json_object_get_double(x);
    }
    return p;
}
struct Transform {
    Pose pose{{0, 0, 0}};
    glm::vec3 scale{1};
    void edit(Json p) {
        keys(p, {"position", "rotation", "scale"});
        check(json_object_object_length(p) != 0, "empty transform");
        if (auto v = member(p, "position")) pose.center = position(v);
        pose.rotation = rotation(p, pose.rotation);
        scale = vector3(p, "scale", scale);
        check(scale.x && scale.y && scale.z, "singular scale");
    }
    glm::mat4 matrix() const {
        return glm::scale(glm::translate(glm::mat4(1), glm::vec3(pose.center)) * glm::mat4_cast(pose.rotation), scale);
    }
    Value describe() const {
        auto out = object();
        out.put("position", pose.center);
        out.put("rotation", pose.rotation);
        out.put("scale", scale);
        return out;
    }
};
struct Camera {
    Transform transform;
    asset::Camera lens;
    explicit Camera(Json p) {
        keys(p, {"position", "rotation", "yfov", "near", "far"});
        transform.pose.center = position(field(p, "position"));
        transform.pose.rotation = rotation(p);
        lens.yfov = factor(p, "yfov", 1);
        lens.nearPlane = factor(p, "near", .01f);
        lens.farPlane = factor(p, "far", 1000);
        check(lens.yfov > 0 && lens.yfov < 3.14159265f && lens.nearPlane > 0 && lens.farPlane > lens.nearPlane,
              "invalid perspective frustum");
    }
    Value describe() const {
        auto out = object();
        out.put("position", transform.pose.center);
        out.put("rotation", transform.pose.rotation);
        out.put("yfov", lens.yfov);
        out.put("near", lens.nearPlane);
        out.put("far", lens.farPlane);
        return out;
    }
};
inline asset::Light readLight(Json p) {
    keys(p, {"type", "color", "intensity"});
    asset::Light light;
    light.type = text(p, "type");
    check(light.type == "point" || light.type == "directional" || light.type == "spot", "unknown light type");
    light.color = vector3(p, "color", glm::vec3(1));
    light.intensity = factor(p, "intensity");
    check(glm::all(glm::greaterThanEqual(light.color, glm::vec3(0))) &&
          glm::all(glm::lessThanEqual(light.color, glm::vec3(1))) && light.intensity >= 0, "invalid light");
    return light;
}
struct Material {
    glm::vec4 color;
    float metallic, roughness;
    explicit Material(Json p) : color(vector4(field(p, "base_color"))), metallic(factor(p, "metallic", 0)),
                                roughness(factor(p, "roughness", .5f)) {
        keys(p, {"base_color", "metallic", "roughness"});
        check(glm::all(glm::greaterThanEqual(color, glm::vec4(0))) && glm::all(glm::lessThanEqual(color, glm::vec4(1))) &&
              metallic >= 0 && metallic <= 1 && roughness >= 0 && roughness <= 1, "invalid material factors");
    }
    Value describe() const {
        auto out = object();
        out.put("base_color", color);
        out.put("metallic", metallic);
        out.put("roughness", roughness);
        return out;
    }
};
struct Playback {
    unsigned clip;
    float time;
    bool loop;
    Playback(Json p, const asset::PrefabAsset *prefab) : clip(number(field(p, "clip"))), time(factor(p, "time", 0)),
                                                        loop(member(p, "loop") && flag(p, "loop")) {
        check(prefab && clip < prefab->scene.library.clips.size(), "missing animation clip", "not_found");
        check(time >= 0 && time <= prefab->scene.library.clips[clip].duration, "time outside clip");
    }
    Value describe() const {
        auto out = object();
        out.put("clip", clip);
        out.put("time", time);
        out.put("loop", loop);
        return out;
    }
};
struct Body {
    rigid::BodyHandle handle{};
    rigid::Part part{};
    rigid::Motion motion = rigid::Motion::dynamic;
    glm::vec3 velocity{}, spin{};
    explicit Body(Json p) {
        keys(p, {"radius", "half_extents", "density", "motion", "velocity", "spin"});
        check(bool(member(p, "radius")) != bool(member(p, "half_extents")), "specify radius or half_extents");
        if (auto r = member(p, "radius")) part.shape = rigid::Ball{scalar(r)};
        else part.shape = rigid::Box{triple(field(p, "half_extents"))};
        part.density = factor(p, "density");
        check(part.density > 0, "density must be positive");
        if (member(p, "motion")) {
            auto m = text(p, "motion");
            if (m == "fixed") motion = rigid::Motion::fixed;
            else if (m == "kinematic") motion = rigid::Motion::kinematic;
            else check(m == "dynamic", "unknown motion");
        }
        velocity = vector3(p, "velocity");
        spin = vector3(p, "spin");
        check(motion != rigid::Motion::fixed || (velocity == glm::vec3(0) && spin == glm::vec3(0)),
              "fixed body cannot move");
    }
    Value describe() const {
        auto out = object();
        if (auto b = std::get_if<rigid::Ball>(&part.shape)) out.put("radius", b->radius);
        else out.put("half_extents", std::get<rigid::Box>(part.shape).half);
        out.put("density", part.density);
        out.put("motion", motion == rigid::Motion::fixed ? "fixed" : motion == rigid::Motion::kinematic ? "kinematic" : "dynamic");
        out.put("velocity", velocity);
        out.put("spin", spin);
        return out;
    }
};
struct Entity {
    unsigned id{};
    std::string name, path;
    const asset::PrefabAsset *prefab{}; // stable entry owned by the session's asset cache
    Transform transform;
    std::optional<asset::Light> light;
    std::optional<Material> material;
    std::optional<Playback> animation;
    std::optional<Body> body;

    Value describe() const {
        auto out = object();
        out.put("entity", id);
        if (!name.empty()) out.put("name", name);
        out.put("transform", transform.describe());
        if (prefab) out.put("asset", path);
        if (material) out.put("material", material->describe());
        if (animation) out.put("animation", animation->describe());
        if (body) out.put("rigid_body", body->describe());
        if (light) {
            auto data = object();
            data.put("type", light->type);
            data.put("color", light->color);
            data.put("intensity", light->intensity);
            out.put("light", std::move(data));
        }
        return out;
    }
};
struct Scene {
    std::map<unsigned, Entity> entities;
    std::optional<Camera> camera;
    glm::vec3 gravity{0, -9.81f, 0};
    unsigned next = 1, ticks = 0;
    bool paused = false;
    std::unique_ptr<rigid::World> world;

    Entity &get(Json p) {
        auto it = entities.find(number(field(p, "entity")));
        check(it != entities.end(), "unknown entity", "not_found");
        return it->second;
    }
    void attach(Entity &e, Body body) {
        // Worst case: one shape per body, four contact points and three rows per point.
        constexpr unsigned pairs = maxBodies * (maxBodies - 1) / 2;
        if (!world) world = std::make_unique<rigid::World>(maxBodies, rigid::Budget{pairs, pairs * 4, pairs * 12, pairs});
        check(world->snapshot().bodies.size() < maxBodies, "body capacity reached", "limit");
        rigid::Body b{};
        b.id = e.id;
        b.pose = e.transform.pose;
        b.parts.push_back(body.part);
        b.motion = body.motion;
        b.velocity = body.velocity;
        b.spin = body.spin;
        body.handle = world->create(std::move(b));
        e.body = std::move(body);
    }
    void advance(unsigned count) {
        check(!paused, "simulation is paused", "conflict");
        check(count > 0 && count <= 600 && ticks <= UINT32_MAX - count, "invalid step count");
        const rigid::Gravity field(gravity);
        auto start = ticks;
        for (; ticks - start < count; ++ticks) {
            if (world && !world->snapshot().bodies.empty()) {
                check(world->step(field).status == rigid::Status::advanced, "step not committed", "simulation_error");
                for (const auto &state : world->snapshot().bodies) {
                    auto &e = entities.at(static_cast<unsigned>(state.id));
                    e.transform.pose = state.current;
                    e.body->velocity = state.velocity;
                    e.body->spin = state.spin;
                }
            }
            for (auto &[id, e] : entities) if (e.animation) {
                auto &a = *e.animation;
                const float end = e.prefab->scene.library.clips[a.clip].duration;
                a.time += static_cast<float>(rigid::Schedule{}.fixedDelta);
                a.time = a.loop && end > 0 ? std::fmod(a.time, end) : std::min(a.time, end);
            }
        }
    }
    Value list() const {
        auto out = array();
        for (auto &[id, e] : entities) out.append(e.describe());
        return out;
    }
    Value clock() const {
        auto out = object();
        out.put("ticks", ticks);
        out.put("paused", paused);
        return out;
    }
    Value describe() const {
        auto out = clock();
        out.put("schema_version", "strataweave.agent.scene.v1");
        out.put("next_id", next);
        out.put("gravity", gravity);
        out.put("entities", list());
        if (camera) out.put("camera", camera->describe());
        return out;
    }
};
} // namespace agent
