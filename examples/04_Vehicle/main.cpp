#include <engine/physics/vehicle_controller.hpp>
#include <engine/resources/preview.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <numbers>

namespace {
namespace car = omg::physics::vehicle;
namespace rigid = omg::physics::rigid;
namespace asset = omg::asset;
using V = glm::vec3;
using M = glm::mat4;

// Planar faces with independent normals and a consistent tangent frame.
void triangle(omg::Mesh &mesh, V a, V b, V c) {
    const V n = glm::normalize(glm::cross(b - a, c - a));
    const glm::vec4 tangent(glm::normalize(b - a), 1);
    for (V p : {a, b, c}) {
        mesh.indices.push_back(unsigned(mesh.vertices.size()));
        auto &vertex = mesh.vertices.emplace_back();
        vertex.position = p;
        vertex.normal = n;
        vertex.tangent = tangent;
    }
}
omg::Mesh cube() {
    omg::Mesh mesh;
    for (int i = 0; i < 3; ++i) {
        for (float side : {-1.f, 1.f}) {
            V p(0), a(0), b(0);
            p[i] = side;
            a[(i + 1) % 3] = side;
            b[(i + 2) % 3] = 1;
            triangle(mesh, p - a - b, p + a - b, p + a + b);
            triangle(mesh, p - a - b, p + a + b, p - a + b);
        }
    }
    mesh.finalize();
    return mesh;
}
omg::Mesh wheel() {
    omg::Mesh mesh;
    const V half{0, 1, 0};
    auto rim = [](int i) {
        const float a = i * std::numbers::pi_v<float> / 12;
        return V(std::cos(a), 0, std::sin(a));
    };
    for (int i = 0; i < 24; ++i) {
        const V a = rim(i), b = rim(i + 1);
        triangle(mesh, a - half, a + half, b + half);
        triangle(mesh, a - half, b + half, b - half);
        triangle(mesh, half, b + half, a + half);
        triangle(mesh, -half, a - half, b - half);
    }
    mesh.finalize();
    return mesh;
}

asset::SceneAsset model(const car::VehicleSpec &spec, const car::VehicleSnapshot &state) {
    asset::SceneAsset scene;
    scene.scenes.emplace_back().roots = {0};
    // Vehicle simulation is +X forward, +Y left, +Z up. Convert once to Y-up.
    auto &root = scene.nodes.emplace_back();
    root.name = "Sedan";
    const auto toAsset = glm::rotate(M(1), -std::numbers::pi_v<float> / 2, V(1, 0, 0));
    root.local = root.world = glm::translate(toAsset, V(state.pose.center)) * glm::mat4_cast(state.pose.rotation) *
                              glm::translate(M(1), -spec.com);
    auto mesh = [&](const char *name, omg::Mesh geometry, glm::vec4 color, V emission = {}) {
        auto &material = scene.materials.emplace_back();
        material.name = name;
        material.baseColor = color;
        material.metallic = .12f;
        material.roughness = .32f;
        material.emissive = emission;
        if (color.a < 1) {
            material.alphaMode = "BLEND";
            material.doubleSided = true;
        }
        auto &item = scene.meshes.emplace_back();
        item.name = name;
        auto &p = item.primitives.emplace_back();
        p.geometry = std::move(geometry);
        p.material = unsigned(scene.materials.size() - 1);
        return unsigned(scene.meshes.size() - 1);
    };
    auto node = [&](unsigned geometry, M local, V half) {
        scene.nodes.front().children.push_back(unsigned(scene.nodes.size()));
        auto &n = scene.nodes.emplace_back();
        n.name = scene.meshes[geometry].name;
        n.mesh = geometry;
        n.local = glm::scale(local, half);
        n.world = scene.nodes.front().world * n.local;
    };
    const auto tires = mesh("Wheel", wheel(), {.018f, .021f, .026f, 1});
    const auto paint = mesh("Paint", cube(), {.72f, .044f, .018f, 1});
    const auto glass = mesh("Glass", cube(), {.18f, .48f, .69f, .35f});
    const auto lamps = mesh("Headlamp", cube(), {1, .93f, .8f, 1},
                            state.controls.headlights ? V(5, 4.2f, 3.5f) : V(0));
    const auto trim = mesh("Trim", cube(), {.2f, .24f, .28f, 1});
    node(paint, glm::translate(M(1), V(0, 0, -.07f)), {spec.half.x, .79f, .25f});
    node(glass, glm::translate(M(1), V(-.1f, 0, .47f)), {1.07f, .72f, .29f});
    node(paint, glm::translate(M(1), V(-.1f, 0, .79f)), {1.11f, .76f, .04f});
    for (float side : {-1.f, 1.f})
        node(lamps, glm::translate(M(1), V(spec.half.x, .55f * side, .04f)), {.032f, .18f, .075f});
    for (unsigned i = 0; i < spec.doorCount; ++i) {
        const auto &d = spec.doors[i];
        const M hinge = glm::rotate(glm::translate(M(1), d.hinge), state.doors[i], d.axis);
        node(paint, glm::translate(hinge, V(-d.length / 2, 0, -.28f)), {d.length / 2, d.thickness / 2, .24f});
        node(glass, glm::translate(hinge, V(-d.length / 2, 0, .25f)), {d.length / 2, .012f, .29f});
    }
    for (unsigned i = 0; i < spec.count; ++i) {
        const auto &s = spec.wheels[i];
        const auto &w = state.wheels[i];
        const V hub = s.mount + s.axis * (s.travel - w.compression);
        const M yaw = glm::rotate(glm::translate(M(1), hub), w.steer, V(0, 0, 1));
        const M roll = glm::rotate(yaw, w.roll, V(0, 1, 0));
        node(tires, roll, {s.radius, s.width / 2, s.radius});
        node(trim, roll, {.16f, .51f * s.width, .045f});
        node(trim, roll, {.045f, .51f * s.width, .16f});
    }
    return scene;
}
} // namespace

int main(int argc, char **argv) {
    rigid::StaticTable road(rigid::Grid{{-32, -32, -32}, 64, {1, 1, 1}}, 1);
    const rigid::WorldTriangle pavement[]{{{-30,-30,0}, {30,-30,0}, {30,30,0}, 1},
                                         {{-30,-30,0}, {30,30,0}, {-30,30,0}, 2}};
    rigid::PagePair pages(1);
    const rigid::Command mount = rigid::Mount{{0, 1}, rigid::cook({1, 10}, 1, {}, pavement)};
    if (rigid::seal(pages, {1, 1, {&mount, 1}}) != rigid::Publish::accepted ||
        rigid::commit(road, pages, 1) != rigid::Commit::applied)
        return 1;
    const auto view = road.view();
    rigid::World world(2, {16, 32, 96, 16});
    car::VehicleSystem vehicles(world);
    const auto spec = car::electricSedan();
    const auto handle = vehicles.spawn({1, spec, {{0, 0, .54}}});
    const rigid::Gravity gravity(V{0, 0, -9.81f});
    vehicles.holdDoor(handle, 1, true);
    for (int tick = 0; tick < 60; ++tick) {
        car::VehicleInput controls;
        controls.headlights = true;
        controls.throttle = tick < 30 ? 0.f : .3f;
        controls.brake = tick < 30 ? 1.f : 0.f;
        if (vehicles.setInput(handle, controls) != car::CommandStatus::applied ||
            vehicles.step(gravity, view) != rigid::Status::advanced)
            return 2;
    }
    const auto &state = vehicles.current(handle);
    const auto scene = model(spec, state);
    const auto instances = asset::instantiateScene(scene);
    const auto wheelCount = std::ranges::count_if(instances, [&](const auto &item) {
        return scene.meshes[item.mesh].name == "Wheel";
    });
    if (wheelCount != 4 || std::abs(state.doors[1]) < 1 || state.pose.center.x <= 0 ||
        state.wheels[0].load <= 0 || state.wheels[0].roll <= 0)
        return 3;
    asset::renderPreview(scene, instances, argc > 1 ? argv[1] : "vehicle.png", "frame", 640, 360);
    std::cout << "wheel_instances=" << wheelCount << " door_rad=" << state.doors[1]
              << " travel_m=" << state.pose.center.x << " speed_m_s=" << state.velocity.x << '\n';
}
