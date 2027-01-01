#include <engine/resources/asset_contract.hpp>
#include <engine/resources/paths.hpp>
#include <engine/resources/preview.hpp>
#include <engine/persistence/slot_io.hpp>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <json-c/json.h>
#include <memory>
#include <stdexcept>
#include <string_view>

namespace {
namespace fs = std::filesystem;
using namespace omg::asset;
using omg::resourceName;
using Json = json_object*;
using Document = std::unique_ptr<json_object, decltype(&json_object_put)>;

Json add(Json parent, const char* key, Json value) {
    json_object_object_add(parent, key, value);
    return value;
}
void text(Json parent, const char* key, const std::string& value) {
    add(parent, key, json_object_new_string_len(value.data(), static_cast<int>(value.size())));
}
void number(Json parent, const char* key, std::uint64_t value) {
    add(parent, key, json_object_new_uint64(value));
}
Json appendObject(Json array) {
    auto object = json_object_new_object();
    json_object_array_add(array, object);
    return object;
}
void vector(Json parent, const char* key, glm::vec3 value) {
    auto array = add(parent, key, json_object_new_array());
    for (float x : {value.x, value.y, value.z}) json_object_array_add(array, json_object_new_double(x));
}
void matrix(Json parent, const char* key, const glm::mat4& value) {
    auto array = add(parent, key, json_object_new_array());
    for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r)
        json_object_array_add(array, json_object_new_double(value[c][r]));
}
void summary(Json root, const AssetInspection& s) {
    text(root, "asset_id", s.assetId);
    text(root, "asset_type", s.assetType);
    text(root, "source", resourceName(s.source));
    number(root, "scene", s.scene);
    auto counts = add(root, "counts", json_object_new_object());
    number(counts, "scenes", s.scenes);
    number(counts, "nodes", s.nodes);
    number(counts, "meshes", s.meshes);
    number(counts, "primitives", s.primitives);
    number(counts, "materials", s.materials);
    number(counts, "skins", s.skins);
    number(counts, "animations", s.animations);
    number(counts, "cameras", s.cameras);
    number(counts, "lights", s.lights);
    number(counts, "morph_targets", s.morphTargets);
    number(counts, "vertices", s.vertices);
    number(counts, "triangles", s.triangles);
    number(counts, "textures", s.textures);
    number(counts, "instances", s.instances);
    number(counts, "drawn_triangles", s.drawnTriangles);
    number(counts, "lods", s.lods);
    number(counts, "sockets", s.sockets);
    number(counts, "anchors", s.anchors);
    number(counts, "colliders", s.colliders);
    number(counts, "prefab_roots", s.roots);
    auto payload = add(root, "payload", json_object_new_object());
    number(payload, "geometry_bytes", s.geometryBytes);
    number(payload, "texture_bytes", s.textureBytes);
    if (s.bounds) {
        auto box = add(root, "bounds", json_object_new_object());
        vector(box, "minimum", s.bounds->minimum);
        vector(box, "maximum", s.bounds->maximum);
    } else add(root, "bounds", nullptr);
    auto dependencies = add(root, "dependencies", json_object_new_array());
    for (const auto& path : s.dependencies)
        json_object_array_add(dependencies, json_object_new_string(resourceName(path).c_str()));
    auto report = add(root, "compatibility", json_object_new_array());
    for (const auto& entry : s.report) {
        auto obj = appendObject(report);
        text(obj, "feature", entry.feature);
        text(obj, "status", entry.status);
        text(obj, "detail", entry.detail);
    }
}
void inspection(Json root, const PrefabAsset& prefab) {
    auto lods = add(root, "lods", json_object_new_array());
    for (const auto& lod : prefab.lods) {
        auto entry = appendObject(lods);
        number(entry, "scene", lod.scene);
        add(entry, "distance", json_object_new_double(lod.distance));
    }
    auto describe = [&](const char* key, const auto& attachments) {
        auto list = add(root, key, json_object_new_array());
        for (const auto& a : attachments) {
            auto entry = appendObject(list);
            text(entry, "name", a.name);
            if (a.node != none) number(entry, "node", a.node);
            matrix(entry, "prefab_matrix", a.world(prefab.scene));
            if constexpr (requires { a.type; }) {
                text(entry, "type", a.type);
                if (a.type == "box") vector(entry, "half_extents", a.halfExtents);
                if (a.radius) add(entry, "radius", json_object_new_double(a.radius));
                if (a.height) add(entry, "height", json_object_new_double(a.height));
                if (a.mesh != none) number(entry, "mesh", a.mesh);
            }
        }
    };
    describe("sockets", prefab.sockets);
    describe("anchors", prefab.anchors);
    describe("colliders", prefab.colliders);
}

struct Options {
    std::string command, pass{"frame"};
    fs::path input, output, report;
    unsigned width{512}, height{512}, iterations{5};
    float distance{};
};
template<class T> T parse(const fs::path& arg) {
    auto s = resourceName(arg);
    T x{};
    const auto end = s.data() + s.size();
    auto result = std::from_chars(s.data(), end, x);
    if (result.ec != std::errc{} || result.ptr != end || !std::isfinite(x) || x < 0)
        throw std::invalid_argument("expected a nonnegative number: " + s);
    return x;
}
Options options(int argc, fs::path::value_type** argv) {
    if (argc < 2) throw std::invalid_argument("usage: sw-asset inspect|validate|render|benchmark <asset> [--report file.json] | capabilities --json");
    Options o;
    o.command = resourceName(argv[1]);
    const bool caps = o.command == "capabilities";
    if (!caps && o.command != "inspect" && o.command != "validate" && o.command != "render" && o.command != "benchmark")
        throw std::invalid_argument("unknown command: " + o.command);
    if (!caps) {
        if (argc < 3) throw std::invalid_argument("missing input path");
        o.input = argv[2];
    }
    for (int i = caps ? 2 : 3; i < argc; ++i) {
        auto arg = resourceName(argv[i]);
        if (arg == "--json") continue;
        if (arg == "--report" && !caps && (i + 1 == argc || resourceName(argv[i + 1]).starts_with("--"))) {
            o.report = o.input.stem();
            if (o.input.extension() == ".json" && o.report.extension() == ".swasset") o.report.replace_extension();
            o.report = o.input.parent_path() / o.report;
            o.report += ".report.json";
            continue;
        }
        if (++i == argc) throw std::invalid_argument("missing argument: " + arg);
        fs::path value = argv[i];
        if (arg == "--report" && !caps) o.report = value;
        else if (arg == "--distance" && !caps) o.distance = parse<float>(value);
        else if (arg == "--output" && o.command == "render") o.output = value;
        else if (arg == "--width" && o.command == "render") o.width = parse<unsigned>(value);
        else if (arg == "--height" && o.command == "render") o.height = parse<unsigned>(value);
        else if (arg == "--pass" && o.command == "render") o.pass = resourceName(value);
        else if (arg == "--iterations" && o.command == "benchmark") o.iterations = parse<unsigned>(value);
        else throw std::invalid_argument("unexpected option: " + arg);
    }
    if (o.command == "render" && o.output.extension() != ".png") throw std::invalid_argument("render requires --output file.png");
    if (o.iterations == 0 || o.iterations > 1000) throw std::invalid_argument("iterations must be in [1,1000]");
    if (!o.report.empty() && (o.report.extension() != ".json" || resourceName(o.report).ends_with(".swasset.json") ||
        (fs::exists(o.report) && fs::exists(o.input) && fs::equivalent(o.report, o.input))))
        throw std::invalid_argument("report must be a separate JSON file");
    return o;
}

void benchmark(Json root, const Options& o) {
    using Clock = std::chrono::steady_clock;
    using Ms = std::chrono::duration<double, std::milli>;
    double load{}, instantiate{};
    for (unsigned i = 0; i < o.iterations; ++i) {
        auto start = Clock::now();
        auto prefab = loadPrefab(o.input);
        auto loaded = Clock::now();
        auto instances = instantiatePrefab(prefab, o.distance);
        auto ready = Clock::now();
        load += Ms(loaded - start).count();
        instantiate += Ms(ready - loaded).count();
        if (i == 0) number(root, "instances", instances.size());
    }
    number(root, "iterations", o.iterations);
    add(root, "mean_load_ms", json_object_new_double(load / o.iterations));
    add(root, "mean_instantiate_ms", json_object_new_double(instantiate / o.iterations));
}
void execute(Json root, const Options& o) {
    if (o.command == "validate") {
        auto result = validateAsset(o.input, o.distance);
        add(root, "valid", json_object_new_boolean(result.valid));
        if (result.valid || !result.inspection.source.empty()) summary(root, result.inspection);
        if (!result.valid) throw std::runtime_error(result.error);
    } else if (o.command == "inspect") {
        auto prefab = loadPrefab(o.input);
        summary(root, inspectAsset(prefab, o.distance));
        inspection(root, prefab);
    } else if (o.command == "render") {
        auto prefab = loadPrefab(o.input);
        if (fs::exists(o.output)) {
            if (fs::equivalent(o.output, prefab.scene.source)) throw std::invalid_argument("output would replace the source");
            for (const auto& dependency : prefab.scene.dependencies)
                if (fs::equivalent(o.output, dependency)) throw std::invalid_argument("output would replace a dependency");
        }
        auto instances = instantiatePrefab(prefab, o.distance);
        auto selected = prefab.selectScene(o.distance);
        renderPreview(prefab.scene, instances, o.output, o.pass, o.width, o.height, selected);
        text(root, "output", resourceName(o.output));
        text(root, "pass", o.pass);
        number(root, "width", o.width);
        number(root, "height", o.height);
        number(root, "scene", selected);
        number(root, "instances", instances.size());
    } else benchmark(root, o);
}
void error(Json root, const char* code, const std::exception& e) {
    add(root, "ok", json_object_new_boolean(false));
    auto issue = add(root, "error", json_object_new_object());
    text(issue, "code", code);
    text(issue, "message", e.what());
}
} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    Document doc(json_object_new_object(), json_object_put);
    auto root = doc.get();
    text(root, "report_version", "strataweave.report.v1");
    Options o;
    int status = 0;
    try {
        o = options(argc, argv);
        if (o.command == "capabilities") {
            std::cout << capabilitiesJson() << '\n';
            return std::cout ? 0 : 1;
        }
        text(root, "command", o.command);
        text(root, "input", resourceName(o.input));
        add(root, "distance", json_object_new_double(o.distance));
        execute(root, o);
        add(root, "ok", json_object_new_boolean(true));
    } catch (const std::exception& e) {
        status = o.command.empty() ? 2 : 1;
        error(root, status == 2 ? "invalid_arguments" : "asset_error", e);
    }
    if (!o.report.empty()) {
        try {
            auto lock = omg::slot_io::lock(o.report, true);
            omg::slot_io::publish(o.report, lock, json_object_to_json_string_ext(root, JSON_C_TO_STRING_PLAIN));
        } catch (const std::exception& e) {
            status = 1;
            error(root, "report_error", e);
        }
    }
    std::cout << json_object_to_json_string_ext(root, JSON_C_TO_STRING_PLAIN) << '\n';
    return std::cout ? status : 1;
}
