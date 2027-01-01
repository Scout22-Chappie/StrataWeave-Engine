#include "grid.hpp"
#include "stats.hpp"
#include <engine/memory/counting_resource.hpp>
#include <engine/renderer/visibility.hpp>
#include <engine/resources/asset_contract.hpp>
#include <engine/resources/resource_manager.hpp>
#include <engine/scene/scene.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <array>
#include <optional>
#include <random>

namespace bench {
namespace {
using namespace omg::asset;
namespace fs = std::filesystem;

struct Workspace {
    const fs::path dir = fs::temp_directory_path() / ("sw-bench-" + std::to_string(std::random_device{}()));
    Workspace() { check(fs::create_directory(dir), "cannot reserve benchmark directory"); }
    ~Workspace() {
        std::error_code ignored;
        fs::remove_all(dir, ignored);
    }
};

const Primitive &surface(const SceneAsset &asset) {
    check(asset.meshes.size() == 1 && asset.meshes.front().primitives.size() == 1, "grid mesh not shared");
    return asset.meshes.front().primitives.front();
}

std::weak_ptr<const omg::TextureImage> texture(const SceneAsset &asset, unsigned size) {
    const auto &material = asset.materials.at(surface(asset).material);
    const auto &image = material.albedo.image;
    check(image && image->width == size && image->height == size && image->srgb, "wrong albedo dimensions or encoding");
    image->validate();
    const auto &pixels = image->rgba;
    check(pixels.size() == 4 * size * size && pixels[4] == 255 && pixels[5] == 1 &&
          pixels[4 * size + 2] == 1 && pixels.back() == 255, "PNG gradient mismatch");
    return image;
}

void measureImport(const Suite &suite, const fs::path &file, Grid grid) {
    auto row = suite.start(grid.textureSize ? "texture" : "triangles");
    const unsigned triangles = 2 * grid.columns * grid.rows;
    count(row, "triangles", triangles);
    writeGrid(file, grid);
    count(row, "glb_bytes", fs::file_size(file));
    if (grid.textureSize) {
        count(row, "texture_edge_px", grid.textureSize);
        count(row, "png_bytes", fs::file_size(file.parent_path() / "ramp.png"));
    }
    const unsigned n = suite.full ? 8 : 1;
    Samples times(n);
    for (unsigned i = 0; i < n; ++i) {
        std::weak_ptr<const omg::TextureImage> image;
        {
            const auto begin = Clock::now();
            const auto asset = loadGltfScene(file);
            times.record(begin);
            const auto &mesh = surface(asset).geometry;
            check(mesh.vertices.size() == (grid.columns + 1) * (grid.rows + 1) &&
                  mesh.indices.size() == triangles * 3 && mesh.bounds.minimum == glm::vec3(0) &&
                  mesh.bounds.maximum == glm::vec3(1, 1, 0) &&
                  mesh.vertices.at(mesh.indices.back()).uv == glm::vec2(1), "invalid grid geometry");
            if (grid.textureSize)
                image = texture(asset, grid.textureSize);
        }
        check(image.expired(), "retained image after scene destruction");
    }
    if (grid.textureSize)
        text(row, "release", "passed");
    times.emit(row, "asset_load_ms");
}

void repeated(const Suite &suite, const fs::path &file) {
    constexpr unsigned copies = 10000;
    const unsigned frames = suite.full ? 120 : 8;
    auto row = suite.start("shared_mesh");
    count(row, "instances", copies);
    writeGrid(file, {1, 1, copies});
    const auto asset = loadGltfScene(file);
    surface(asset);
    Samples times(frames);
    std::vector<Instance> instances;
    for (unsigned frame = 0; frame <= frames; ++frame) {
        const auto begin = Clock::now();
        auto next = instantiateScene(asset);
        if (frame)
            times.record(begin);
        check(next.size() == copies, "missing repeated mesh");
        for (const auto &instance : next) {
            const auto index = instance.node;
            check(instance.mesh == 0 && instance.world[3] == glm::vec4(index % 100, 0, -int(index / 100), 1),
                  "shared mesh transform mismatch");
        }
        if (frame == frames)
            instances = std::move(next);
    }
    times.emit(row, "instantiate_ms");

    row = suite.start("lod");
    count(row, "instances", copies);
    PrefabAsset prefab;
    prefab.lods = {{20, 1}, {60, 2}};
    // Assemble three equal-extent scenes from independent indexed grids.
    for (unsigned resolution : {8u, 4u, 1u}) {
        writeGrid(file, {resolution, resolution});
        auto level = loadGltfScene(file);
        auto &scene = prefab.scene;
        const unsigned id = unsigned(scene.meshes.size());
        scene.meshes.push_back(std::move(level.meshes.at(0)));
        scene.nodes.emplace_back().mesh = id;
        scene.scenes.emplace_back().roots.push_back(id);
    }
    check(prefab.selectScene(19) == 0 && prefab.selectScene(20) == 1 && prefab.selectScene(60) == 2,
          "incorrect inclusive LOD boundary");
    const auto projection = omg::Camera{}.projection(16.f / 9.f);
    Samples cull(frames);
    std::array<unsigned, 3> hits{};
    std::uint64_t triangles{};
    for (unsigned frame = 0; frame <= frames; ++frame) {
        hits.fill(0);
        triangles = 0;
        const glm::vec3 eye{50, .5f, 6.f + float(frame % 24) * .25f};
        const auto begin = Clock::now();
        const auto vp = glm::translate(projection, -eye);
        for (const auto &instance : instances) {
            if (!omg::intersectsFrustum(instance.bounds, vp))
                continue;
            const auto distance = glm::distance(glm::vec3(instance.world[3]), eye);
            const auto id = prefab.selectScene(distance);
            const auto root = prefab.scene.scenes.at(id).roots.at(0);
            const auto mesh = prefab.scene.nodes.at(root).mesh;
            triangles += prefab.scene.meshes.at(mesh).primitives.at(0).geometry.indices.size() / 3;
            ++hits.at(id);
        }
        if (frame)
            cull.record(begin);
        check(hits[0] && hits[1] && hits[2] && hits[0] + hits[1] + hits[2] < copies &&
              triangles == 128 * hits[0] + 32 * hits[1] + 2 * hits[2], "invalid frustum or LOD selection");
    }
    count(row, "last_near", hits[0]);
    count(row, "last_middle", hits[1]);
    count(row, "last_far", hits[2]);
    count(row, "last_selected_triangles", triangles);
    cull.emit(row, "cpu_frame_ms");
}

void characters(const Suite &suite, const fs::path &file) {
    constexpr unsigned copies = 16;
    auto row = suite.start("skinned");
    writeGrid(file, {16, 16, copies, true});
    auto asset = loadGltfScene(file);
    const auto vertices = unsigned(surface(asset).geometry.vertices.size());
    count(row, "characters", copies);
    count(row, "vertices_per_character", vertices);
    const unsigned frames = suite.full ? 120 : 8;
    Samples times(frames);
    for (unsigned frame = 0; frame <= frames; ++frame) {
        const float seconds = float(frame % 32) / 32.f;
        const auto begin = Clock::now();
        evaluateScene(asset, 0, seconds);
        // instantiateScene skins every vertex to derive exact world-space bounds.
        const auto instances = instantiateScene(asset);
        if (frame)
            times.record(begin);
        check(instances.size() == copies, "missing animated instance");
        for (const auto &instance : instances) {
            // The animated joint carries half the weight of each vertex.
            const glm::vec3 p{2.f * float(instance.skin), .5f * seconds, 0};
            check(instance.skin < copies && instance.bounds.minimum == p &&
                  instance.bounds.maximum == p + glm::vec3(1, 1, 0), "animated skinning mismatch");
        }
    }
    times.emit(row, "cpu_frame_ms");
}

void unload(const Suite &suite, const fs::path &file) {
    auto row = suite.start("load_unload");
    constexpr unsigned size = 64;
    writeGrid(file, {16, 16, 1, false, size});
    const unsigned cycles = suite.full ? 500 : 10;
    Samples load(cycles), unloadTimes(cycles);
    omg::CountingResource memory;
    omg::TaskSystem pool(2);
    // A std::pmr::map can own a sentinel allocation even when empty.
    std::optional<omg::ResourceManager> owner(std::in_place, pool, &memory);
    auto &cache = *owner;
    const auto emptyIndex = memory.liveBytes();
    for (unsigned i = 0; i < cycles; ++i) {
        auto request = [&] {
            return cache.request<SceneAsset>(omg::ResourceType::mesh, "grid.glb", [file] { return loadGltfScene(file); });
        };
        const auto begin = Clock::now();
        const auto a = request();
        const auto b = request();
        cache.wait(a);
        auto lease = cache.get(a);
        load.record(begin);
        check(a == b && lease && cache.references(a) == 2 && cache.get(b) == lease, "cache did not share scene");
        std::weak_ptr<const SceneAsset> scene = lease;
        const auto image = texture(*lease, size);
        const auto release = Clock::now();
        check(cache.release(a) && cache.references(b) == 1 && cache.release(b), "cache release rejected");
        lease.reset();
        unloadTimes.record(release);
        check(cache.state(a) == omg::ResourceState::unloaded && scene.expired() && image.expired() &&
              memory.liveBytes() == emptyIndex, "retained scene, texture or index allocation");
    }
    owner.reset();
    count(row, "cycles", cycles);
    count(row, "index_pmr_peak_bytes", memory.peakBytes());
    count(row, "index_pmr_live_bytes_after_release", memory.liveBytes());
    check(memory.peakBytes() > emptyIndex && !memory.liveBytes() &&
          memory.allocations() == memory.deallocations(), "cache PMR release mismatch");
    text(row, "release", "passed");
    load.emit(row, "request_to_ready_ms");
    unloadTimes.emit(row, "release_ms");
}
} // namespace

void assets(const Suite &suite) {
    const Workspace workspace;
    const auto file = workspace.dir / "grid.glb";
    for (auto grid : {Grid{100, 50}, Grid{250, 200}, Grid{1000, 500}})
        measureImport(suite, file, grid);
    repeated(suite, file);
    characters(suite, file);
    for (auto size : {2048u, 4096u})
        measureImport(suite, file, {1, 1, 1, false, size});
    unload(suite, file);
}
} // namespace bench
