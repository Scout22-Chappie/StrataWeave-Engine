#include "engine/resources/asset_contract.hpp"
#include "engine/resources/glb_reader.hpp"
#include "asset_capabilities.hpp"
#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <initializer_list>
#include <stdexcept>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace omg::asset {
namespace {
namespace fs = std::filesystem;
using glb::Json;
using glb::field;
using glb::item;
using glb::member;
using glb::scalar;
using glb::stringValue;
using glb::triple;
using Names = std::unordered_set<std::string>;
constexpr std::uint64_t instanceLimit = 1'000'000;

[[noreturn]] void invalid(const std::string& reason) { throw std::runtime_error(reason); }

struct Capabilities {
    std::string json;
    Names features;
    Capabilities() {
        auto doc = glb::parseJson({reinterpret_cast<const std::uint8_t*>(detail::manifest), sizeof(detail::manifest) - 1});
        auto root = doc.get();
        auto jpeg = field(field(root, "textures"), "JPEG");
#ifdef SW_WITH_JPEG
        json_object_object_add(jpeg, "import", json_object_new_string("supported"));
#else
        json_object_object_add(jpeg, "import", json_object_new_string("unsupported"));
#endif
        auto list = field(root, "features");
        for (std::size_t i = 0; i < glb::length(list); ++i) features.emplace(stringValue(item(list, i)));
        for (auto key : {"extensions", "textures"}) {
            json_object_iter entry;
            json_object_object_foreachC(field(root, key), entry) {
                if (stringValue(field(entry.val, "import")) == "supported") features.emplace(entry.key);
            }
        }
        json = json_object_to_json_string_ext(root, JSON_C_TO_STRING_PLAIN);
    }
};
const Capabilities& capabilities() {
    static const Capabilities value;
    return value;
}

// Closed objects: a misspelled field must not quietly select its default.
void keys(Json object, std::initializer_list<std::string_view> allowed) {
    if (!json_object_is_type(object, json_type_object)) invalid("expected object");
    json_object_iter entry;
    json_object_object_foreachC(object, entry) {
        if (!entry.val || std::ranges::find(allowed, entry.key) == allowed.end())
            invalid(std::string("unexpected or null field: ") + entry.key);
    }
}
std::string name(Json value) {
    auto text = stringValue(value);
    if (text.empty() || std::ranges::any_of(text, [](unsigned char c) { return c < 32; }))
        invalid("expected nonempty string without control characters");
    return std::string(text);
}
void expect(Json object, const char* key, std::string_view expected) {
    if (stringValue(field(object, key)) != expected) invalid(std::string("unsupported ") + key);
}
unsigned integer(Json value) {
    if (json_object_is_type(value, json_type_double)) {
        double n = json_object_get_double(value);
        if (n >= 0 && n <= UINT32_MAX && std::floor(n) == n) return static_cast<unsigned>(n);
        invalid("expected uint32");
    }
    return glb::number(value);
}
unsigned index(Json value, std::size_t size, const char* kind) {
    unsigned i = integer(value);
    if (i >= size || i == none) invalid(std::string(kind) + " index out of range");
    return i;
}
float positive(Json object, const char* key) {
    float x = scalar(field(object, key));
    if (x <= 0) invalid(std::string(key) + " must be positive");
    return x;
}
template<class F> void array(Json object, const char* key, F consume, std::size_t limit = SIZE_MAX) {
    if (auto values = member(object, key)) {
        auto count = glb::length(values);
        if (count > limit) invalid(std::string(key) + " exceeds item limit");
        for (std::size_t i = 0; i < count; ++i) consume(item(values, i));
    }
}
fs::path sourcePath(const fs::path& sidecar, const std::string& source) {
    if ((!source.ends_with(".glb") && !source.ends_with(".gltf")) || source == ".glb" || source == ".gltf" ||
        source.starts_with('/') || source.find_first_of(":\\") != std::string::npos || source.contains("//"))
        invalid("expected relative .glb or .gltf source");
    fs::path relative(std::u8string(source.begin(), source.end()));
    for (const auto& part : relative)
        if (part == "." || part == "..") invalid("source contains a dot segment");
    auto base = fs::canonical(sidecar.parent_path());
    auto resolved = fs::canonical(base / relative);
    auto local = resolved.lexically_relative(base);
    if (local.empty() || *local.begin() == ".." || !fs::is_regular_file(resolved))
        invalid("source must be a regular file inside the sidecar directory");
    return resolved;
}
glm::mat4 transform(Json object) {
    glm::mat4 matrix(1);
    if (auto t = member(object, "translation")) matrix = glm::translate(matrix, triple(t));
    if (auto r = member(object, "rotation")) {
        if (glb::length(r) != 4) invalid("rotation must be XYZW");
        glm::quat q(scalar(item(r, 3)), scalar(item(r, 0)), scalar(item(r, 1)), scalar(item(r, 2)));
        if (std::abs(glm::dot(q, q) - 1.f) > 1.e-4f || std::abs(q.w) > 1 || std::abs(q.x) > 1 ||
            std::abs(q.y) > 1 || std::abs(q.z) > 1) invalid("rotation must be a unit quaternion");
        matrix *= glm::mat4_cast(glm::normalize(q));
    }
    if (auto s = member(object, "scale")) {
        auto v = triple(s);
        if (v.x == 0 || v.y == 0 || v.z == 0) invalid("singular scale");
        matrix = glm::scale(matrix, v);
    }
    return matrix;
}
void readAttachment(Attachment& result, Json object, const SceneAsset& scene, Names& names) {
    result.name = name(field(object, "name"));
    if (!names.insert(result.name).second) invalid("duplicate attachment: " + result.name);
    if (auto node = member(object, "node")) result.node = index(node, scene.nodes.size(), "node");
    result.local = transform(object);
}
void collider(ColliderAsset& c, Json object, const SceneAsset& scene, Names& names) {
    readAttachment(c, object, scene, names);
    c.type = stringValue(field(object, "type"));
    if (c.type == "box") {
        keys(object, {"name", "node", "translation", "rotation", "scale", "type", "half_extents"});
        c.halfExtents = triple(field(object, "half_extents"));
        if (glm::any(glm::lessThanEqual(c.halfExtents, glm::vec3(0)))) invalid("box half_extents must be positive");
    } else if (c.type == "sphere" || c.type == "capsule") {
        keys(object, {"name", "node", "translation", "rotation", "scale", "type", "radius", "height"});
        c.radius = positive(object, "radius");
        if (c.type == "capsule") c.height = positive(object, "height");
        else if (member(object, "height")) invalid("sphere cannot have height");
    } else if (c.type == "triangle_mesh" || c.type == "convex_hull") {
        keys(object, {"name", "node", "translation", "rotation", "scale", "type", "mesh"});
        c.mesh = index(field(object, "mesh"), scene.meshes.size(), "collider mesh");
    } else invalid("unsupported collider type: " + c.type);
}
void physics(PrefabPhysics& p, Json object) {
    keys(object, {"motion", "density", "friction", "restitution", "group", "mask", "trigger"});
    if (auto motion = member(object, "motion")) {
        p.motion = stringValue(motion);
        if (p.motion != "static" && p.motion != "dynamic" && p.motion != "kinematic") invalid("unknown motion");
    }
    if (member(object, "density")) p.density = positive(object, "density");
    if (auto value = member(object, "friction")) p.friction = scalar(value);
    if (auto value = member(object, "restitution")) p.restitution = scalar(value);
    if (auto value = member(object, "group")) p.group = integer(value);
    if (auto value = member(object, "mask")) p.mask = integer(value);
    if (!p.group || p.friction < 0 || p.restitution < 0 || p.restitution > 1) invalid("invalid physics parameters");
    if (auto value = member(object, "trigger")) {
        if (!json_object_is_type(value, json_type_boolean)) invalid("trigger must be boolean");
        p.trigger = json_object_get_boolean(value) != 0;
    }
}
void budgets(AssetBudgets& b, Json object) {
    keys(object, {"max_vertices", "max_triangles", "max_drawn_triangles", "max_instances", "max_nodes",
                  "max_texture_bytes", "max_geometry_bytes"});
    if (auto v = member(object, "max_vertices")) b.vertices = integer(v);
    if (auto v = member(object, "max_triangles")) b.triangles = integer(v);
    if (auto v = member(object, "max_drawn_triangles")) b.drawnTriangles = integer(v);
    if (auto v = member(object, "max_instances")) b.instances = integer(v);
    if (auto v = member(object, "max_nodes")) b.nodes = integer(v);
    if (auto v = member(object, "max_texture_bytes")) b.textureBytes = integer(v);
    if (auto v = member(object, "max_geometry_bytes")) b.geometryBytes = integer(v);
}

// Payload bytes, not vector capacity, allocator overhead, GPU memory or peak RSS.
template<class T> std::uint64_t bytes(const std::vector<T>& v) { return v.size() * sizeof(T); }
void countPayload(const SceneAsset& scene, AssetInspection& stats) {
    stats.nodes = scene.nodes.size();
    stats.meshes = scene.meshes.size();
    for (const auto& mesh : scene.meshes) for (const auto& p : mesh.primitives) {
        const auto& g = p.geometry;
        ++stats.primitives;
        stats.vertices += g.vertices.size();
        stats.triangles += g.indices.size() / 3;
        stats.morphTargets += p.targets.size();
        stats.geometryBytes += bytes(g.vertices) + bytes(g.indices) + bytes(g.subsets) + bytes(g.skin) +
                               bytes(p.uv1) + bytes(p.alpha);
        for (const auto& set : p.influences) stats.geometryBytes += bytes(set.joints) + bytes(set.weights);
        for (const auto& t : p.targets) stats.geometryBytes += bytes(t.positions) + bytes(t.normals) + bytes(t.tangents);
    }
    std::unordered_set<const TextureImage*> images;
    for (const auto& m : scene.materials) {
        for (auto binding : {&m.albedo, &m.normal, &m.metallicRoughness, &m.occlusion, &m.emission}) {
            if (auto image = binding->image.get(); image && images.insert(image).second)
                stats.textureBytes += image->bytes().size();
        }
    }
    stats.textures = images.size();
}
void check(std::uint64_t actual, std::uint64_t limit, const char* metric) {
    if (actual > limit) invalid(std::string(metric) + " exceeded: " + std::to_string(actual) + " > " + std::to_string(limit));
}
void checkBudgets(const PrefabAsset& prefab) {
    const auto& b = prefab.budgets;
    const auto& scene = prefab.scene;
    check(scene.nodes.size(), b.nodes, "max_nodes");
    if (b.vertices != UINT64_MAX || b.triangles != UINT64_MAX || b.geometryBytes != UINT64_MAX || b.textureBytes != UINT64_MAX) {
        AssetInspection stats;
        countPayload(scene, stats);
        check(stats.vertices, b.vertices, "max_vertices");
        check(stats.triangles, b.triangles, "max_triangles");
        check(stats.geometryBytes, b.geometryBytes, "max_geometry_bytes");
        check(stats.textureBytes, b.textureBytes, "max_texture_bytes");
    }
    // Bound the Cartesian product before instantiation. A cheap LOD0 cannot hide an over-budget later level.
    std::vector<std::uint64_t> triangles;
    if (b.drawnTriangles != UINT64_MAX) {
        triangles.resize(scene.meshes.size());
        for (std::size_t i = 0; i < triangles.size(); ++i)
            for (const auto& p : scene.meshes[i].primitives) triangles[i] += p.geometry.indices.size() / 3;
    }
    std::vector<unsigned> pending;
    auto level = [&](unsigned selected) {
        std::uint64_t count{}, drawn{};
        pending = scene.scenes.at(selected).roots;
        while (!pending.empty()) {
            const auto& node = scene.nodes.at(pending.back());
            pending.pop_back();
            pending.insert(pending.end(), node.children.begin(), node.children.end());
            if (node.mesh == none) continue;
            auto copies = std::max<std::uint64_t>(node.instances.size(), 1) * prefab.instances.size();
            count += copies;
            check(count, std::min(b.instances, instanceLimit), "max_instances");
            if (!triangles.empty()) {
                drawn += copies * triangles.at(node.mesh);
                check(drawn, b.drawnTriangles, "max_drawn_triangles");
            }
        }
    };
    level(prefab.sceneIndex);
    for (const auto& lod : prefab.lods) level(lod.scene);
}

// json-c can accept NaN and Infinity even in strict mode. These would make
// round-tripping arbitrary producer properties yield invalid JSON.
void checkProperties(Json value) {
    if (json_object_is_type(value, json_type_double) && !std::isfinite(json_object_get_double(value)))
        invalid("non-finite custom property");
    if (json_object_is_type(value, json_type_array)) {
        for (std::size_t i = 0; i < glb::length(value); ++i) checkProperties(json_object_array_get_idx(value, i));
    } else if (json_object_is_type(value, json_type_object)) {
        json_object_iter entry;
        json_object_object_foreachC(value, entry) { checkProperties(entry.val); }
    }
}

PrefabAsset readSidecar(const fs::path& path) {
    if (fs::file_size(path) > 4u << 20) invalid("sidecar exceeds 4 MiB");
    auto doc = glb::parseJson(glb::readFile(path));
    auto root = doc.get();
    keys(root, {"$schema", "schema_version", "asset_id", "asset_type", "source", "units", "coordinate_system",
                "scene", "lods", "sockets", "anchors", "colliders", "physics", "instances", "required_features",
                "optional_features", "budgets", "custom_properties"});
    if (auto schema = member(root, "$schema")) name(schema);
    expect(root, "schema_version", "strataweave.asset.v1");
    auto units = field(root, "units");
    keys(units, {"length", "time"});
    expect(units, "length", "m");
    expect(units, "time", "s");
    auto axes = field(root, "coordinate_system");
    keys(axes, {"handedness", "up", "quaternion"});
    expect(axes, "handedness", "right");
    expect(axes, "up", "Y");
    expect(axes, "quaternion", "XYZW");
    PrefabAsset result;
    result.assetId = name(field(root, "asset_id"));
    result.assetType = name(field(root, "asset_type"));
    if (auto properties = member(root, "custom_properties")) {
        if (!json_object_is_type(properties, json_type_object)) invalid("custom_properties must be an object");
        checkProperties(properties);
        result.customProperties = json_object_to_json_string_ext(properties, JSON_C_TO_STRING_PLAIN);
    }
    Names features;
    auto feature = [&](Json value, bool required) {
        auto key = name(value);
        if (!features.insert(key).second) invalid("duplicate feature: " + key);
        if (required && !capabilities().features.contains(key)) invalid("unsupported required feature: " + key);
        (required ? result.requiredFeatures : result.optionalFeatures).push_back(std::move(key));
    };
    array(root, "required_features", [&](Json v) { feature(v, true); });
    array(root, "optional_features", [&](Json v) { feature(v, false); });
    auto& scene = result.scene;
    scene = loadGltfScene(sourcePath(path, name(field(root, "source"))));
    scene.dependencies.push_back(path);
    for (const auto& key : result.optionalFeatures)
        if (!capabilities().features.contains(key)) scene.report.push_back({key, "unsupported", "optional sidecar feature"});
    result.sceneIndex = scene.defaultScene;
    if (auto v = member(root, "scene")) result.sceneIndex = index(v, scene.scenes.size(), "scene");
    if (result.sceneIndex >= scene.scenes.size()) invalid("source has no default scene");
    std::unordered_set<unsigned> levels{result.sceneIndex};
    array(root, "lods", [&](Json v) {
        keys(v, {"distance", "scene"});
        Lod lod{positive(v, "distance"), index(field(v, "scene"), scene.scenes.size(), "LOD scene")};
        if ((!result.lods.empty() && lod.distance <= result.lods.back().distance) || !levels.insert(lod.scene).second)
            invalid("LOD distances must increase and scenes must be distinct");
        result.lods.push_back(lod);
    }, 64);
    auto attachments = [&](const char* key, std::vector<Attachment>& out) {
        Names seen;
        array(root, key, [&](Json v) {
            keys(v, {"name", "node", "translation", "rotation", "scale"});
            readAttachment(out.emplace_back(), v, scene, seen);
        });
    };
    attachments("sockets", result.sockets);
    attachments("anchors", result.anchors);
    Names colliders;
    array(root, "colliders", [&](Json v) { collider(result.colliders.emplace_back(), v, scene, colliders); });
    if (auto v = member(root, "physics")) physics(result.physics, v);
    if (auto v = member(root, "budgets")) budgets(result.budgets, v);
    if (member(root, "instances")) {
        result.instances.clear();
        array(root, "instances", [&](Json v) {
            keys(v, {"translation", "rotation", "scale"});
            result.instances.push_back(transform(v));
        }, 65536);
        if (result.instances.empty()) invalid("explicit instances must not be empty");
    }
    checkBudgets(result);
    return result;
}
} // namespace

std::string capabilitiesJson() { return capabilities().json; }

glm::mat4 Attachment::world(const SceneAsset& scene, const glm::mat4& root) const {
    auto result = node == none ? root * local : root * scene.nodes.at(node).world * local;
    for (int col = 0; col < 4; ++col) for (int row = 0; row < 4; ++row)
        if (!std::isfinite(result[col][row])) invalid("non-finite transform: " + name);
    return result;
}
unsigned PrefabAsset::selectScene(float distance) const {
    if (!std::isfinite(distance) || distance < 0) invalid("distance must be finite and nonnegative");
    auto next = std::ranges::upper_bound(lods, distance, {}, &Lod::distance);
    return next == lods.begin() ? sceneIndex : (next - 1)->scene;
}
PrefabAsset loadPrefab(const fs::path& path) {
    if (resourceName(path.filename()).ends_with(".swasset.json")) {
        try { return readSidecar(resourcePath(path)); }
        catch (const std::runtime_error& e) { invalid(resourceName(path) + ": " + e.what()); }
    }
    if (path.extension() != ".glb" && path.extension() != ".gltf") invalid("expected .glb, .gltf or .swasset.json");
    PrefabAsset result;
    result.scene = loadGltfScene(path);
    result.sceneIndex = result.scene.defaultScene;
    result.assetId = resourceName(path.stem());
    result.assetType = "scene";
    return result;
}
std::vector<Instance> instantiatePrefab(const PrefabAsset& prefab, float distance) {
    const auto scene = prefab.selectScene(distance);
    if (prefab.instances.empty()) return {};
    auto out = instantiateScene(prefab.scene, scene, prefab.instances.front());
    if (out.empty() || prefab.instances.size() == 1) return out;
    check(prefab.instances.size(), instanceLimit / out.size(), "prefab root count");
    out.reserve(out.size() * prefab.instances.size());
    for (std::size_t i = 1; i < prefab.instances.size(); ++i) {
        auto batch = instantiateScene(prefab.scene, scene, prefab.instances[i]);
        out.insert(out.end(), batch.begin(), batch.end());
    }
    return out;
}
AssetInspection inspectAsset(const PrefabAsset& prefab, float distance) {
    const auto& scene = prefab.scene;
    AssetInspection stats;
    stats.assetId = prefab.assetId;
    stats.assetType = prefab.assetType;
    stats.source = scene.source;
    stats.scene = prefab.selectScene(distance);
    stats.scenes = scene.scenes.size();
    stats.materials = scene.materials.size();
    stats.skins = scene.skins.size();
    stats.animations = scene.library.clips.size();
    stats.cameras = scene.cameras.size();
    stats.lights = scene.lights.size();
    stats.lods = prefab.lods.size();
    stats.sockets = prefab.sockets.size();
    stats.anchors = prefab.anchors.size();
    stats.colliders = prefab.colliders.size();
    stats.roots = prefab.instances.size();
    stats.dependencies = scene.dependencies;
    stats.report = scene.report;
    countPayload(scene, stats);
    auto instances = instantiatePrefab(prefab, distance);
    stats.instances = instances.size();
    for (const auto& instance : instances) {
        for (int i = 0; i < 3; ++i)
            if (!std::isfinite(instance.bounds.minimum[i]) || !std::isfinite(instance.bounds.maximum[i]))
                invalid("non-finite instance bounds");
        for (const auto& p : scene.meshes.at(instance.mesh).primitives) stats.drawnTriangles += p.geometry.indices.size() / 3;
        if (!stats.bounds) stats.bounds = instance.bounds;
        else {
            stats.bounds->minimum = glm::min(stats.bounds->minimum, instance.bounds.minimum);
            stats.bounds->maximum = glm::max(stats.bounds->maximum, instance.bounds.maximum);
        }
    }
    return stats;
}
AssetInspection inspectAsset(const fs::path& path, float distance) { return inspectAsset(loadPrefab(path), distance); }
AssetValidation validateAsset(const fs::path& path, float distance) {
    try {
        auto inspection = inspectAsset(path, distance);
        for (const auto& entry : inspection.report)
            if (entry.feature == "image/jpeg" && entry.status == "not_decoded")
                return {false, entry.detail, std::move(inspection)};
        return {true, {}, std::move(inspection)};
    }
    catch (const std::exception& e) { return {false, e.what(), {}}; }
}
} // namespace omg::asset
