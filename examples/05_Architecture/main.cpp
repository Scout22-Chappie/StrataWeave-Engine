#include <engine/geometry/mesh.hpp>
#include <engine/resources/resource_manager.hpp>
#include <engine/scene/scene.hpp>

#include <array>
#include <cmath>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>

namespace {
using namespace omg;

// One shared unit box. Side faces bind material 0; horizontal faces bind 1.
Mesh box() {
    Mesh mesh;
    auto face = [&](glm::vec3 normal, glm::vec3 tangent) {
        const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
        const auto bitangent = glm::cross(normal, tangent);
        for (auto uv : {glm::vec2(0, 0), glm::vec2(1, 0), glm::vec2(1, 1), glm::vec2(0, 1)}) {
            Vertex vertex{};
            vertex.position = .5f * normal + (uv.x - .5f) * tangent + (uv.y - .5f) * bitangent;
            vertex.normal = normal;
            vertex.uv = uv;
            vertex.tangent = glm::vec4(tangent, 1);
            mesh.vertices.push_back(vertex);
        }
        for (auto index : {0u, 1u, 2u, 0u, 2u, 3u})
            mesh.indices.push_back(base + index);
    };
    for (float side : {-1.f, 1.f}) {
        face({side, 0, 0}, {0, 0, 1});
        face({0, 0, side}, {1, 0, 0});
    }
    for (float side : {-1.f, 1.f})
        face({0, side, 0}, {1, 0, 0});
    mesh.subsets = {{0, 24, 0}, {24, 12, 1}};
    mesh.finalize();
    return mesh;
}

ScenePrefab roomTemplate() {
    Scene templateScene;
    const auto room = templateScene.create();
    auto panel = [&](glm::dvec3 position, glm::vec3 scale) {
        const auto entity = templateScene.create({position, {1, 0, 0, 0}, scale});
        templateScene.setParent(entity, room);
        templateScene.entities().add<MeshRenderer>(entity, MeshRenderer{"panel", {"plaster", "oak"}, {}});
        return entity;
    };
    const auto floor = panel({0, -.1, 0}, {6, .2f, 5});
    templateScene.entities().add<SceneName>(floor, SceneName{"floor"});
    panel({0, 1.5, -2.45}, {6, 3, .1f});
    panel({0, 3.1, 0}, {6, .2f, 5});
    for (double side : {-1., 1.}) {
        panel({side * 2.95, 1.5, 0}, {.1f, 3, 4.8f});
        panel({side * 1.8, 1.5, 2.45}, {2.4f, 3, .1f});
    }
    panel({0, 2.6, 2.45}, {1.2f, .8f, .1f});
    const auto lamp = templateScene.create({{0, 2.6, 0}});
    templateScene.setParent(lamp, room);
    templateScene.entities().add<SceneLight>(lamp, SceneLight{SceneLight::Kind::point, {1, .9f, .7f}, 220, 5});
    return templateScene.capture(room);
}
} // namespace

int main(int argc, char **argv) {
    using namespace omg;
    TaskSystem pool(1);
    ResourceManager assets(pool);
    const auto panel = assets.request<Mesh>(ResourceType::mesh, "panel", box);
    const auto room = roomTemplate();
    Scene scene;
    const auto building = scene.create();
    const std::map<std::string, glm::vec3> albedo{{"plaster", {.8f, .8f, .8f}}, {"oak", {.5f, .25f, .12f}},
                                                  {"slate", {.12f, .14f, .18f}}, {"tile", {.7f, .7f, .6f}}};
    const std::array finishes{"oak", "slate", "tile"};
    for (std::size_t i = 0; i < finishes.size(); ++i) {
        const std::array patches{PrefabOverride{0, Transform{{double(i) * 6, 0, 0}}},
                                 PrefabOverride{0, SceneName{"room-" + std::to_string(i + 1)}},
                                 PrefabOverride{1, MaterialOverride{1, finishes[i]}}};
        scene.instantiate(room, building, patches);
    }
    scene.createCamera({6, 1.6, 5}, {6, 1.3, 0});
    assets.wait(panel);
    const auto mesh = assets.get(panel);
    assets.release(panel);
    std::size_t triangles = 0;
    scene.entities().each<MeshRenderer>([&](Entity, const MeshRenderer &draw) {
        if (draw.mesh != "panel")
            throw std::runtime_error("missing mesh");
        for (const auto &part : mesh->subsets) {
            if (!albedo.contains(draw.materials.at(part.materialSlot)))
                throw std::runtime_error("missing material");
            triangles += part.count / 3;
        }
    });
    // Evaluate the direct diffuse response at each floor center, without a GPU.
    std::size_t lights = 0;
    scene.entities().each<SceneLight>([&](Entity lamp, const SceneLight &light) {
        const auto owner = scene.parent(lamp);
        const auto children = scene.children(owner);
        const auto floor = children.at(0);
        const auto surface = scene.worldMatrix64(floor) * glm::dvec4(0, .5, 0, 1);
        const auto ray = glm::dvec3(scene.worldMatrix64(lamp)[3] - surface);
        const auto distance = glm::length(ray);
        if (!(distance > 0 && distance < light.range && ray.y > 0))
            throw std::runtime_error("floor center outside light cone");
        const auto &finish = scene.entities().get<MeshRenderer>(floor)->materials.at(1);
        const auto response = albedo.at(finish) * light.color *
            float(light.intensity * ray.y / (glm::pi<double>() * distance * distance * distance));
        std::cout << scene.entities().get<SceneName>(owner)->value << " x=" << surface.x
                  << " material=" << finish << " diffuse=" << response.r << ',' << response.g << ','
                  << response.b << '\n';
        ++lights;
    });
    std::cout << "shared meshes=1 triangles=" << triangles << " lights=" << lights << '\n';
    if (argc == 2)
        scene.save(argv[1]);
    return triangles == 288 && lights == 3 ? 0 : 1;
}
