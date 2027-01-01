#include "composition.hpp"
#include "engine/persistence/slot_io.hpp"
#include <array>
#include <chrono>
#include <iostream>

namespace agent {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
constexpr std::size_t maxSceneBytes = 4 * 1024 * 1024;
constexpr Text methods[] = {
    "create_scene", "load_scene", "save_scene", "inspect_scene", "create_entity", "destroy_entity",
    "list_entities", "add_component", "update_component", "set_transform", "load_asset", "instantiate_prefab",
    "set_material", "create_light", "set_camera", "play_animation", "step_simulation", "pause_simulation",
    "raycast", "inspect_physics", "capture_frame", "capture_depth", "capture_normal", "capture_object_id",
    "query_performance", "validate_scene", "list_capabilities"};

Value capabilities() {
    auto result = object(), names = array();
    for (auto m : methods) names.append(m);
    result.put("protocol", "strataweave.agent.v1");
    result.put("methods", std::move(names));
    result.put("fixed_delta", rigid::Schedule{}.fixedDelta);
    result.put("max_entities", maxEntities);
    result.put("max_bodies", maxBodies);
    result.put("renderer", "cpu_preview");
    return result;
}

// Workspace is chosen by the operator, not the client. No path in a request
// can change it. Also constrain existing file types before opening for write.
class Workspace {
    fs::path root;
  public:
    explicit Workspace(const fs::path &dir) : root(fs::canonical(dir)) {
        check(fs::is_directory(root), "root must be an existing directory", "path_denied");
    }
    fs::path resolve(Text name, Text suffix, bool writing = false) const {
        check(name.ends_with(suffix) && !name.starts_with('/') && name.find_first_of("\\:") == Text::npos,
              "invalid relative path or extension", "path_denied");
        auto relative = fs::path(std::u8string_view(reinterpret_cast<const char8_t *>(name.data()), name.size()));
        fs::path path = root;
        for (const auto &component : relative) {
            auto part = omg::resourceName(component);
            check(!part.empty() && part.back() != '.' && part.back() != ' ' &&
                  part.find_first_of("<>\"|?*") == std::string::npos, "invalid path component", "path_denied");
            path /= component;
            check(!fs::is_symlink(fs::symlink_status(path)), "links are not allowed", "path_denied");
        }
        const auto rel = fs::canonical(path.parent_path()).lexically_relative(root);
        check(!rel.empty() && *rel.begin() != "..", "outside workspace", "path_denied");
        if (!writing || fs::exists(path)) {
            check(fs::is_regular_file(path), "expected existing regular file", "io_error");
            check(fs::hard_link_count(path) == 1, "hard links are not allowed", "path_denied");
        }
        return path;
    }
};

double elapsed(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

class Session {
    Workspace workspace;
    std::map<std::string, asset::PrefabAsset, std::less<>> assets;
    std::optional<Scene> active;
    std::optional<Composition> render;
    double loadMs{}, stepMs{}, captureMs{};
    std::uint64_t steps{}, captures{};

    const asset::PrefabAsset &load(Text path) {
        if (auto it = assets.find(path); it != assets.end()) return it->second;
        check(path.ends_with(".glb") || path.ends_with(".gltf") || path.ends_with(".swasset.json"),
              "expected .glb, .gltf or .swasset.json", "path_denied");
        auto file = workspace.resolve(path, "");
        auto start = Clock::now();
        try {
            auto it = assets.emplace(path, asset::loadPrefab(file)).first;
            loadMs += elapsed(start);
            return it->second;
        } catch (const std::exception &e) {
            throw Error("asset_error", e.what());
        }
    }
    Scene restore(Json doc) {
        keys(doc, {"schema_version", "gravity", "camera", "ticks", "paused", "next_id", "entities"});
        check(text(doc, "schema_version") == "strataweave.agent.scene.v1", "unknown scene version", "invalid_scene");
        Scene s;
        s.gravity = triple(field(doc, "gravity"));
        s.ticks = number(field(doc, "ticks"));
        s.paused = flag(doc, "paused");
        s.next = number(field(doc, "next_id"));
        check(s.next != 0, "invalid next_id", "invalid_scene");
        if (auto camera = member(doc, "camera")) s.camera.emplace(camera);
        auto list = field(doc, "entities");
        check(length(list) <= maxEntities, "too many entities", "limit");
        for (std::size_t i = 0; i < length(list); ++i) {
            auto v = item(list, i);
            keys(v, {"entity", "name", "transform", "asset", "light", "material", "rigid_body", "animation"});
            auto id = number(field(v, "entity"));
            check(id && id < s.next && !s.entities.contains(id), "invalid or duplicate entity", "invalid_scene");
            auto &e = s.entities[id];
            e.id = id;
            if (member(v, "name")) e.name = text(v, "name");
            e.transform.edit(field(v, "transform"));
            if (member(v, "asset")) {
                e.path = text(v, "asset");
                e.prefab = &load(e.path);
            }
            if (auto l = member(v, "light")) e.light = readLight(l);
            if (auto m = member(v, "material")) {
                check(e.prefab && !e.prefab->scene.meshes.empty(), "material needs a mesh", "invalid_scene");
                e.material.emplace(m);
            }
            if (auto a = member(v, "animation")) {
                keys(a, {"clip", "loop", "time"});
                e.animation.emplace(a, e.prefab);
            }
            if (auto b = member(v, "rigid_body")) s.attach(e, Body(b));
        }
        return s;
    }
    Value create(Scene &scene, Text method, Json p) {
        check(scene.entities.size() < maxEntities && scene.next != UINT32_MAX, "entity capacity reached", "limit");
        Entity e;
        e.id = scene.next;
        if (method == "instantiate_prefab") {
            keys(p, {"asset", "name", "transform"});
            e.path = text(p, "asset");
            auto it = assets.find(e.path);
            check(it != assets.end(), "load_asset first", "not_found");
            e.prefab = &it->second;
        } else if (method == "create_light") {
            keys(p, {"light", "name", "transform"});
            e.light = readLight(field(p, "light"));
        } else keys(p, {"name", "transform"});
        if (member(p, "name")) e.name = text(p, "name");
        if (auto t = member(p, "transform")) e.transform.edit(t);
        return scene.entities.emplace(scene.next++, std::move(e)).first->second.describe();
    }
    Value component(Scene &scene, Text method, Json p) {
        keys(p, {"entity", "component", "data"});
        auto &e = scene.get(p);
        auto kind = text(p, "component");
        auto data = field(p, "data");
        const bool update = method == "update_component";
        auto expect = [=](bool exists) {
            check(exists == update, update ? "missing component" : "component already present", "conflict");
        };
        if (kind == "light") {
            expect(e.light.has_value());
            e.light = readLight(data);
        } else if (kind == "material") {
            expect(e.material.has_value());
            check(e.prefab && !e.prefab->scene.meshes.empty(), "material needs a mesh", "conflict");
            e.material = Material(data);
        } else if (kind == "rigid_body") {
            expect(e.body.has_value());
            Body b(data);
            if (update) {
                check(b.motion == e.body->motion, "body motion type is immutable", "conflict");
                b.handle = e.body->handle;
                scene.world->replaceShape(b.handle, {b.part});
                if (b.motion != rigid::Motion::fixed) scene.world->setVelocity(b.handle, b.velocity, b.spin);
                e.body = std::move(b);
            } else scene.attach(e, std::move(b));
        } else throw Error("invalid_params", "unknown component");
        return e.describe();
    }
    static Value raycast(const Scene &s, Json p) {
        keys(p, {"origin", "direction", "max_distance"});
        auto origin = position(field(p, "origin"));
        auto direction = position(field(p, "direction"));
        auto distance = scalar(field(p, "max_distance"));
        check(glm::length(direction) > 0 && distance > 0, "invalid ray");
        auto hit = s.world ? s.world->raycast(origin, direction, distance) : std::nullopt;
        auto result = object();
        result.put("hit", hit.has_value());
        if (hit) {
            result.put("entity", hit->id);
            result.put("point", hit->point);
            result.put("normal", hit->normal);
            result.put("distance", hit->distance);
        }
        return result;
    }
    static Value inspectPhysics(const Scene &s) {
        auto result = s.clock(), bodies = array();
        for (const auto &[id, e] : s.entities) if (e.body) bodies.append(e.describe());
        result.put("bodies", std::move(bodies));
        result.put("contacts", s.world ? s.world->contacts().size() : 0u);
        result.put("gravity", s.gravity);
        result.put("fixed_delta", rigid::Schedule{}.fixedDelta);
        return result;
    }
    const Composition &compose(const Scene &scene) {
        try {
            if (!render) render.emplace(scene);
            return *render;
        } catch (const Error &) {
            throw;
        } catch (const std::exception &e) {
            throw Error("invalid_scene", e.what());
        }
    }
    Value snapshot(const Scene &scene, Text pass, Json p) {
        keys(p, {"path", "width", "height"});
        auto path = text(p, "path");
        auto file = workspace.resolve(path, ".png", true);
        unsigned w = integer(p, "width", 512), h = integer(p, "height", 512);
        check(w && h && w <= 4096 && h <= 4096, "dimensions must be 1..4096");
        const auto start = Clock::now();
        try {
            compose(scene).capture(file, pass, w, h);
        } catch (const Error &) {
            throw;
        } catch (const std::exception &e) {
            throw Error("capture_error", e.what());
        }
        captureMs += elapsed(start);
        ++captures;
        auto result = object();
        result.put("path", path);
        result.put("width", w);
        result.put("height", h);
        result.put("pass", pass);
        return result;
    }
  public:
    explicit Session(const fs::path &dir) : workspace(dir) {}
    Value run(Text method, Json p) {
        check(std::ranges::find(methods, method) != std::end(methods), "unsupported method", "unknown_method");
        check(json_object_is_type(p, json_type_object), "params must be an object");
        if (method == "list_capabilities") {
            keys(p, {});
            return capabilities();
        }
        if (method == "query_performance") {
            keys(p, {});
            auto result = object();
            result.put("assets", assets.size());
            result.put("load_ms", loadMs);
            result.put("steps", steps);
            result.put("step_ms", stepMs);
            result.put("captures", captures);
            result.put("capture_ms", captureMs);
            return result;
        }
        if (method == "load_asset") {
            keys(p, {"path"});
            auto path = text(p, "path");
            auto &prefab = load(path);
            auto result = object(), clips = array(), report = array();
            result.put("asset", path);
            result.put("nodes", prefab.scene.nodes.size());
            result.put("meshes", prefab.scene.meshes.size());
            for (const auto &clip : prefab.scene.library.clips) {
                auto c = object();
                c.put("name", clip.name);
                c.put("duration", clip.duration);
                clips.append(std::move(c));
            }
            for (const auto &r : prefab.scene.report) {
                auto entry = object();
                entry.put("feature", r.feature);
                entry.put("status", r.status);
                entry.put("detail", r.detail);
                report.append(std::move(entry));
            }
            result.put("clips", std::move(clips));
            result.put("report", std::move(report));
            return result;
        }
        if (method == "create_scene") {
            keys(p, {"gravity"});
            auto g = vector3(p, "gravity", {0, -9.81f, 0});
            active.emplace().gravity = g;
            render.reset();
            return active->describe();
        }
        if (method == "load_scene") {
            keys(p, {"path"});
            auto file = workspace.resolve(text(p, "path"), ".swscene.json");
            auto bytes = omg::slot_io::readFile(file, maxSceneBytes);
            check(bytes.has_value(), "scene missing", "io_error");
            active = restore(parse(*bytes).get());
            render.reset();
            return active->describe();
        }
        check(active.has_value(), "create_scene or load_scene first", "no_scene");
        auto &s = *active;
        if (method == "save_scene") {
            keys(p, {"path"});
            auto path = text(p, "path");
            auto file = workspace.resolve(path, ".swscene.json", true);
            auto doc = s.describe();
            auto bytes = doc.encode();
            check(bytes.size() <= maxSceneBytes, "scene file too large", "limit");
            omg::slot_io::publish(file, omg::slot_io::lock(file, true), bytes);
            auto result = object();
            result.put("path", path);
            return result;
        }
        if (method == "inspect_scene" || method == "list_entities" || method == "inspect_physics") {
            keys(p, {});
            if (method == "inspect_scene") return s.describe();
            return method == "list_entities" ? s.list() : inspectPhysics(s);
        }
        if (method == "raycast") return raycast(s, p);
        if (method == "pause_simulation") {
            keys(p, {"paused"});
            s.paused = flag(p, "paused");
            return s.clock();
        }
        if (method == "validate_scene") {
            keys(p, {});
            return compose(s).validate();
        }
        if (method.starts_with("capture_")) return snapshot(s, method.substr(8), p);
        // Remaining commands change the sampled pose or the scene topology.
        render.reset();
        if (method == "create_entity" || method == "instantiate_prefab" || method == "create_light")
            return create(s, method, p);
        if (method == "add_component" || method == "update_component") return component(s, method, p);
        if (method == "destroy_entity") {
            keys(p, {"entity"});
            auto &e = s.get(p);
            if (e.body) s.world->destroy(e.body->handle);
            auto result = object();
            result.put("entity", e.id);
            s.entities.erase(e.id);
            return result;
        }
        if (method == "set_transform") {
            keys(p, {"entity", "transform"});
            auto &e = s.get(p);
            auto t = e.transform;
            t.edit(field(p, "transform"));
            if (e.body) s.world->setPose(e.body->handle, t.pose);
            e.transform = t;
            return e.describe();
        }
        if (method == "set_material") {
            keys(p, {"entity", "material"});
            auto &e = s.get(p);
            check(e.prefab && !e.prefab->scene.meshes.empty(), "material needs a mesh", "conflict");
            e.material = Material(field(p, "material"));
            return e.describe();
        }
        if (method == "set_camera") {
            s.camera = Camera(p);
            return s.camera->describe();
        }
        if (method == "play_animation") {
            keys(p, {"entity", "clip", "time", "loop"});
            auto &e = s.get(p);
            e.animation = Playback(p, e.prefab);
            return e.describe();
        }
        if (method == "step_simulation") {
            keys(p, {"steps"});
            auto n = integer(p, "steps", 1);
            auto start = Clock::now();
            s.advance(n);
            stepMs += elapsed(start);
            steps += n;
            return s.clock();
        }
        throw Error("unknown_method", "unsupported method");
    }
};

Value response(Session &session, Text line, bool oversized) {
    auto reply = object();
    auto failRequest = [&](Text code, Text message) {
        auto error = object();
        error.put("code", code);
        error.put("message", message);
        reply.put("error", std::move(error));
        reply.put("ok", false);
    };
    reply.put("id", Value(static_cast<Json>(nullptr)));
    try {
        check(!oversized, "request exceeds 64 KiB", "limit");
        auto doc = parse(line);
        auto id = number(field(doc.get(), "id"));
        reply.put("id", id);
        keys(doc.get(), {"id", "method", "params"});
        auto method = text(doc.get(), "method");
        auto result = session.run(method, field(doc.get(), "params"));
        reply.put("method", method);
        reply.put("ok", true);
        reply.put("result", std::move(result));
    } catch (const Error &e) {
        failRequest(e.code, e.what());
    } catch (const std::invalid_argument &e) {
        failRequest("invalid_params", e.what());
    } catch (const std::system_error &e) {
        failRequest("io_error", e.what());
    } catch (const std::exception &e) {
        Text message = e.what();
        if (message.starts_with("GLB: ")) failRequest("invalid_params", message.substr(5));
        else failRequest("engine_error", message);
    }
    return reply;
}
} // namespace agent

#ifdef _WIN32
int wmain(int argc, wchar_t **argv) try {
#else
int main(int argc, char **argv) try {
#endif
    if (argc != 3 || std::filesystem::path(argv[1]) != "--root") {
        std::cerr << "usage: sw-agent --root DIRECTORY\n";
        return 2;
    }
    agent::Session session(argv[2]);
    std::array<char, 65537> line;
    while (std::cin.getline(line.data(), line.size()) || std::cin.gcount()) {
        const bool oversized = std::cin.fail() && !std::cin.eof();
        auto n = static_cast<std::size_t>(std::cin.gcount());
        if (oversized) {
            std::cin.clear();
            std::cin.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
        } else if (!std::cin.eof()) --n;
        std::cout << agent::response(session, {line.data(), n}, oversized).encode() << std::endl;
        if (!std::cout) return 1;
    }
    return std::cin.bad() ? 1 : 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
