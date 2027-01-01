#include <engine/core/application.hpp>
#include <engine/resources/resource_manager.hpp>
#include <engine/scene/scene.hpp>
#include <engine/threading/task_system.hpp>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <stdexcept>
#include <string>
#include <utility>

namespace {
struct StartupError {};
struct Host final : omg::ApplicationHooks {
    int shutdowns{};
    void initialize() override { throw StartupError{}; }
    void startup() override { throw std::logic_error("startup after failure"); }
    omg::FrameAction poll() override { return omg::FrameAction::quit; }
    void update(const omg::FrameTiming &) override { throw std::logic_error("unexpected update"); }
    void render() override { throw std::logic_error("unexpected render"); }
    void shutdown() noexcept override { ++shutdowns; }
};

void check(bool condition, const char *message) {
    if (!condition)
        throw std::runtime_error(message);
}

template <class E, class F> void rejects(F action, const char *message) {
    try {
        action();
    } catch (const E &) {
        return;
    }
    throw std::runtime_error(message);
}

struct TemporaryDirectory {
    std::filesystem::path path;
    TemporaryDirectory() {
        const auto base = std::filesystem::temp_directory_path();
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        for (unsigned i = 0;; ++i) {
            path = base / ("sw-foundation-" + std::to_string(stamp) + "-" + std::to_string(i));
            if (std::filesystem::create_directory(path))
                return;
        }
    }
    ~TemporaryDirectory() {
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }
};

void testHierarchy() {
    using namespace omg;
    Scene scene;
    const glm::dvec3 origin(1.e12, 0, 0);
    const auto child = scene.create({{1.25, 2, 3}});
    const auto room = scene.create({origin, {1, 0, 0, 0}, {-2, 1, 3}});
    scene.setParent(child, room);
    check(scene.worldMatrix(child, origin)[3] == glm::vec4(-2.5f, 2, 9, 1), "relative world pose");
    scene.setWorldPosition(child, origin + glm::dvec3(.25, 0, -3));
    check(scene.transform(child).position == glm::dvec3(-.125, 0, -1), "inverse parent pose");
    scene.transform(room).scale.z = 0;
    rejects<std::invalid_argument>([&] { scene.setWorldPosition(child, origin); }, "singular parent");
    scene.transform(room).scale.z = 3;
    rejects<std::invalid_argument>([&] { scene.setParent(room, child); }, "parent cycle");
    scene.entities().add<SceneName>(room, SceneName{"gallery"});
    scene.entities().add<MeshRenderer>(child, MeshRenderer{"arm", {"alloy", "glass"}, {.75f}});
    scene.entities().add<SkinnedMeshRenderer>(child, SkinnedMeshRenderer{"robot"});
    scene.entities().add<SceneBody>(child, SceneBody{SceneBody::Motion::kinematic});
    scene.entities().add<SceneCollider>(child, SceneCollider{"gripper", true, 2, 4});
    scene.entities().add<SceneAnimation>(child, SceneAnimation{"grasp", .25, 2});
    scene.entities().add<Velocity>(child, Velocity{{0, .5, 0}});
    const auto socket = scene.create({{0, 1, 0}});
    scene.setParent(socket, child);
    scene.entities().add<SceneLight>(socket, SceneLight{SceneLight::Kind::spot, {1, .5f, 0}, 20});
    scene.entities().add<Camera>(socket).mode = Projection::Orthographic;
    scene.step(.25);
    const auto prefab = scene.capture(room);
    const std::array patches{PrefabOverride{0, Transform{{10, 0, 0}}},
                             PrefabOverride{1, MaterialOverride{0, "paint"}}};
    const auto copy = scene.instantiate(prefab, room, patches);
    check(scene.parent(copy.at(0)) == room && scene.parent(copy.at(2)) == copy.at(1),
          "subtree remapping");
    check(scene.entities().get<MeshRenderer>(copy[1])->materials[0] == "paint" &&
          scene.entities().get<MeshRenderer>(child)->materials[0] == "alloy" &&
          prefab.nodes[1].mesh->materials[0] == "alloy", "instance isolation");
    const std::array invalid{PrefabOverride{1, MaterialOverride{2, "bad"}}};
    rejects<std::out_of_range>([&] { scene.instantiate(prefab, {}, invalid); }, "invalid material slot");
    check(scene.children() == std::vector<Entity>{room}, "instance rollback");
    check(scene.destroyTree(copy[0]) && !scene.entities().alive(copy[2]) &&
          scene.children(room) == std::vector<Entity>{child}, "selective subtree deletion");
    rejects<std::logic_error>([&] {
        std::as_const(scene).entities().each<MeshRenderer>([&](Entity e, const MeshRenderer &) {
            scene.destroy(e);
        });
    }, "structural mutation in const query");

    TemporaryDirectory dir;
    const auto file = dir.path / "gallery.swscene";
    scene.save(file);
    auto corrupt = prefab;
    corrupt.nodes[0].parent = 2;
    rejects<std::invalid_argument>([&] { corrupt.save(file); }, "cyclic prefab replaced valid file");
    const auto restored = Scene::load(file);
    const auto root = restored->children().at(0);
    const auto arm = restored->children(root).at(0);
    const auto lens = restored->children(arm).at(0);
    const auto &components = std::as_const(*restored).entities();
    check(!components.alive(child) && components.get<SceneName>(root)->value == "gallery" &&
          restored->worldMatrix64(lens) == scene.worldMatrix64(socket) &&
          restored->worldMatrix(lens, origin)[3].x == .25f, "persistent identity and coordinates");
    check(components.has<Velocity, SceneBody, SceneCollider, SceneAnimation, SkinnedMeshRenderer>(arm) &&
          components.get<SceneBody>(arm)->motion == SceneBody::Motion::kinematic &&
          components.get<SceneCollider>(arm)->mask == 4 && components.get<SceneCollider>(arm)->trigger &&
          components.get<SceneAnimation>(arm)->seconds == .75 &&
          components.get<Velocity>(arm)->metersPerSecond.y == .5 &&
          components.get<SkinnedMeshRenderer>(arm)->skin == "robot" &&
          components.get<MeshRenderer>(arm)->weights.at(0) == .75f &&
          components.get<MeshRenderer>(arm)->materials.at(1) == "glass" &&
          components.get<Camera>(lens)->mode == Projection::Orthographic &&
          components.get<SceneLight>(lens)->intensity == 20, "persistent component payloads");
    restored->destroy(arm);
    restored->create();
    check(restored->parent(lens) == Entity{}, "orphan reattached to recycled entity");
    std::filesystem::resize_file(file, std::filesystem::file_size(file) - 1);
    rejects<std::invalid_argument>([&] { Scene::load(file); }, "truncated scene accepted");
}

void testResources() {
    using namespace omg;
    int source = 2;
    TaskSystem workers(1);
    ResourceManager cache(workers);
    auto raw = cache.request<int>(ResourceType::mesh, "raw", [&] {
        if (source < 0)
            throw std::domain_error("invalid source");
        return source;
    });
    auto twice = cache.requestAfter<int>(ResourceType::mesh, "twice", [](int n) { return n * 2; }, raw);
    auto sum = cache.requestAfter<int>(ResourceType::mesh, "sum", [](int a, int b) { return a + b; },
                                       raw, twice);
    cache.wait(sum);
    auto original = cache.get(sum);
    check(*original == 6 && cache.dependencies(sum)[1] == twice.id &&
          cache.references(raw) == 3, "dependency publication");
    rejects<std::invalid_argument>([&] {
        cache.requestAfter<int>(ResourceType::mesh, "sum", [](int a, int b) { return a - b; }, twice, raw);
    }, "incompatible cache hit");
    check(cache.release(twice) && !cache.release(twice), "released dependency pin");
    source = -1;
    check(cache.reload(raw), "reload rejected");
    rejects<std::domain_error>([&] { cache.wait(sum); }, "load failure did not propagate");
    check(cache.error(sum) && cache.state(sum) == ResourceState::failed && cache.get(sum) == original,
          "lost previous snapshot or loader error");
    source = 5;
    check(cache.reload(raw), "retry rejected");
    cache.wait(sum);
    check(*cache.get(sum) == 15 && *original == 6 && !cache.error(sum), "dependent reload");
    check(cache.release(raw) && cache.references(raw) == 2 && cache.release(sum) &&
          cache.state(raw) == ResourceState::unloaded && *original == 6, "dependency lifetime");

    TemporaryDirectory dir;
    const auto path = dir.path / "sample.bin";
    std::ofstream(path, std::ios::binary) << "old";
    const auto file = cache.requestFile(ResourceType::mesh, path);
    cache.wait(file);
    const auto old = cache.get(file);
    std::ofstream(path, std::ios::binary) << "newer";
    check(cache.reload(file), "file reload rejected");
    cache.wait(file);
    check(old->at(0) == std::byte{'o'} && cache.get(file)->at(0) == std::byte{'n'} &&
          cache.residentBytes() == 5, "file hot reload or byte accounting");
    cache.release(file);

    cache.setBudget(8);
    auto sized = [](int n) { return ResourcePayload<int>{n, 8}; };
    auto a = cache.request<int>(ResourceType::texture, "a", [=] { return sized(1); });
    auto b = cache.request<int>(ResourceType::texture, "b", [=] { return sized(2); });
    cache.wait(a);
    cache.wait(b);
    cache.release(a);
    cache.release(b);
    auto again = cache.request<int>(ResourceType::texture, "a", [] { return 99; });
    check(again == a && *cache.get(again) == 1, "retained cache miss");
    cache.release(again);
    cache.collect();
    check(cache.state(b) == ResourceState::unloaded && cache.residentBytes() == 8,
          "budget did not evict least recently used resource");

    auto pinned = cache.request<int>(ResourceType::texture, "a", [] { return 99; });
    std::promise<void> gate;
    auto fence = workers.submit([ready = gate.get_future().share()] { ready.get(); });
    cache.setBudget(0);
    check(cache.releaseAfter(pinned, fence) && !cache.release(pinned), "double release before fence");
    cache.collect();
    check(*cache.get(pinned) == 1, "released before fence");
    auto queued = cache.request<int>(ResourceType::mesh, "queued", [] { return 7; });
    check(cache.cancelIfExclusive(queued) && cache.error(queued) &&
          cache.state(queued) == ResourceState::failed, "queued cancellation");
    cache.release(queued);
    gate.set_value();
    fence.get();
    cache.collect();
    check(cache.state(pinned) == ResourceState::unloaded && cache.residentBytes() == 0,
          "deferred resource survived completed fence");
}
}

int main() {
    Host host;
    try {
        omg::Application(host).run();
        return 1;
    } catch (StartupError &) {
        if (host.shutdowns != 1) return 2;
    }
    omg::TaskSystem pool(2);
    int distance = 0;
    const auto task = pool.submit([&] { distance = 7; });
    pool.submitAfter(task, [&] { distance *= 2; }).get();
    omg::Scene scene;
    const auto parent = scene.create();
    const auto child = scene.create();
    scene.transform(parent).position.x = distance;
    scene.transform(child).position.x = 3;
    scene.setParent(child, parent);
    if (scene.worldMatrix(child)[3].x != 17) return 3;
    if (!scene.destroy(child)) return 4;
    const auto replacement = scene.create();
    if (scene.destroy(child) || !scene.entities().alive(replacement)) return 5;
    omg::EventDispatcher<int> events;
    int received = 0;
    auto token = events.subscribe(&received, [&](int v) { received += v; });
    events.post(4);
    events.dispatch();
    events.post(8);
    token.reset();
    events.dispatch();
    if (received != 4) return 6;
    testHierarchy();
    testResources();
    return 0;
}
