#pragma once

#include "scene.hpp"
#include "engine/resources/preview.hpp"
#include <array>

namespace agent {
// One render scene per pose. A mesh set is shared by all instances with the same
// source and material factors. Nodes and joints are independent per prefab root.
class Composition {
    asset::SceneAsset output;
    std::vector<unsigned> owners;
    std::vector<asset::Instance> instances;
    using MeshKey = std::pair<std::string, std::array<float, 6>>;

    unsigned nodeCount() const { return static_cast<unsigned>(output.nodes.size()); }
    void root(asset::Node node, unsigned owner) {
        check(nodeCount() < 65536, "too many expanded nodes", "limit");
        output.scenes.front().roots.push_back(nodeCount());
        output.nodes.push_back(std::move(node));
        owners.push_back(owner);
    }
    static void shift(unsigned &index, unsigned base) {
        if (index != asset::none) index += base;
    }
    void copyMeshes(const asset::SceneAsset &source, const std::optional<Material> &override) {
        unsigned base = static_cast<unsigned>(output.materials.size());
        output.materials.insert(output.materials.end(), source.materials.begin(), source.materials.end());
        if (override) {
            output.materials.emplace_back(); // default material for primitives without one
            for (auto i = base; i < output.materials.size(); ++i) {
                auto &m = output.materials[i];
                m.baseColor = override->color;
                m.metallic = override->metallic;
                m.roughness = override->roughness;
            }
        }
        for (const auto &mesh : source.meshes) {
            auto &copy = output.meshes.emplace_back(mesh);
            for (auto &prim : copy.primitives) {
                if (override && prim.material == asset::none) prim.material = static_cast<unsigned>(output.materials.size() - 1);
                else shift(prim.material, base);
            }
        }
    }
    void append(const Entity &e, unsigned meshBase) {
        const auto &prefab = *e.prefab;
        const auto &source = prefab.scene;
        const auto &scene = source.scenes.at(prefab.selectScene(0));
        check(source.nodes.size() <= (65536u - nodeCount()) / prefab.instances.size(), "too many expanded nodes", "limit");
        asset::SceneAsset pose;
        if (e.animation) {
            pose.nodes = source.nodes;
            pose.library.nodes = source.library.nodes;
            pose.library.order = source.library.order;
            pose.library.clips.push_back(source.library.clips.at(e.animation->clip));
            asset::evaluateScene(pose, 0, e.animation->time);
        }
        const auto &nodes = e.animation ? pose.nodes : source.nodes;
        const auto cameras = static_cast<unsigned>(output.cameras.size());
        const auto lights = static_cast<unsigned>(output.lights.size());
        output.cameras.insert(output.cameras.end(), source.cameras.begin(), source.cameras.end());
        output.lights.insert(output.lights.end(), source.lights.begin(), source.lights.end());
        for (const auto &instance : prefab.instances) {
            const auto rootMatrix = e.transform.matrix() * instance;
            const auto base = nodeCount();
            const auto skins = static_cast<unsigned>(output.skins.size());
            for (auto r : scene.roots) output.scenes.front().roots.push_back(base + r);
            for (const auto &skin : source.skins) {
                auto &copy = output.skins.emplace_back(skin);
                shift(copy.skeleton, base);
                for (auto &joint : copy.joints) joint += base;
            }
            for (const auto &n : nodes) {
                auto &copy = output.nodes.emplace_back(n);
                owners.push_back(e.id);
                copy.world = rootMatrix * n.world;
                for (auto &child : copy.children) child += base;
                shift(copy.mesh, meshBase);
                shift(copy.camera, cameras);
                shift(copy.light, lights);
                shift(copy.skin, skins);
            }
            for (auto r : scene.roots) output.nodes[base + r].local = rootMatrix * nodes[r].local;
        }
    }
  public:
    explicit Composition(const Scene &scene) {
        output.scenes.emplace_back();
        if (scene.camera) {
            asset::Node n;
            n.camera = 0;
            n.world = n.local = scene.camera->transform.matrix();
            output.cameras.push_back(scene.camera->lens);
            root(std::move(n), 0);
        }
        std::map<MeshKey, unsigned> meshes;
        for (auto &[id, e] : scene.entities) {
            if (e.light) {
                asset::Node n;
                n.light = static_cast<unsigned>(output.lights.size());
                n.world = n.local = e.transform.matrix();
                output.lights.push_back(*e.light);
                root(std::move(n), id);
            }
            if (!e.prefab) continue;
            std::array<float, 6> factors{-1};
            if (auto &m = e.material) factors = {m->color.r, m->color.g, m->color.b, m->color.a, m->metallic, m->roughness};
            auto [it, added] = meshes.try_emplace(MeshKey{e.path, factors}, static_cast<unsigned>(output.meshes.size()));
            if (added) copyMeshes(e.prefab->scene, e.material);
            append(e, it->second);
        }
        instances = asset::instantiateScene(output);
    }
    Value validate() const {
        auto items = array();
        for (const auto &instance : instances) {
            auto item = object();
            item.put("entity", owners.at(instance.node));
            item.put("object_id", instance.node + 1);
            item.put("min", instance.bounds.minimum);
            item.put("max", instance.bounds.maximum);
            item.put("origin", glm::vec3(instance.world[3]));
            items.append(std::move(item));
        }
        auto result = object();
        result.put("valid", true);
        result.put("instances", std::move(items));
        return result;
    }
    void capture(const std::filesystem::path &path, Text pass, unsigned w, unsigned h) const {
        check(!instances.empty(), "capture requires mesh instances", "conflict");
        asset::renderPreview(output, instances, path, pass, w, h);
    }
};
} // namespace agent
