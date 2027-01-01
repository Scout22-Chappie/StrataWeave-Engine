#include <engine/resources/asset_contract.hpp>
#include <algorithm>
#include <bit>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
namespace fs = std::filesystem;
using namespace omg::asset;
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
struct Workspace {
    fs::path path = fs::temp_directory_path() / ("sw-contract-" + std::to_string(std::random_device{}()));
    Workspace() { require(fs::create_directory(path), "could not isolate temporary workspace"); }
    ~Workspace() { std::error_code ec; fs::remove_all(path, ec); }
};
void write(const fs::path& path, std::string_view bytes) {
    std::ofstream out(path, std::ios::binary);
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
}
void put(std::string& dst, std::uint32_t n) {
    for (int shift = 0; shift < 32; shift += 8) dst.push_back(static_cast<char>(n >> shift));
}
void robot(const fs::path& dir) {
    std::string bin;
    for (float f : {0.f,0.f,0.f, 1.f,0.f,0.f, 0.f,1.f,0.f}) put(bin, std::bit_cast<std::uint32_t>(f));
    const std::string scene = R"({"asset":{"version":"2.0"},"scene":0,
      "scenes":[{"nodes":[0,2]},{"nodes":[3]}],
      "nodes":[{"name":"base","translation":[3,0,0],"children":[1]},
               {"name":"elbow","mesh":0,"translation":[0,2,0],"rotation":[0,0,1,0]},
               {"mesh":0,"translation":[2,1,0]}, {"mesh":0,"translation":[0,0,5]}],
      "meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],
      "accessors":[{"bufferView":0,"type":"VEC3","componentType":5126,"count":3,"min":[0,0,0],"max":[1,1,0]}],
      "bufferViews":[{"buffer":0,"byteLength":36}],"buffers":[{"byteLength":36)";
    write(dir / "arm.bin", bin);
    write(dir / "arm.gltf", scene + R"(,"uri":"arm.bin"}]})");
    std::string json = scene + "}]}";
    while (json.size() % 4) json += ' ';
    std::string glb;
    put(glb, 0x46546c67); put(glb, 2); put(glb, static_cast<std::uint32_t>(28 + json.size() + bin.size()));
    put(glb, static_cast<std::uint32_t>(json.size())); put(glb, 0x4e4f534a); glb += json;
    put(glb, static_cast<std::uint32_t>(bin.size())); put(glb, 0x004e4942); glb += bin;
    write(dir / "arm.glb", glb);
}
std::string sidecar(const std::string& extra, const std::string& source = "arm.glb") {
    return R"({"schema_version":"strataweave.asset.v1","asset_id":"fixture:arm","asset_type":"robot",
       "units":{"length":"m","time":"s"},"coordinate_system":{"up":"Y","handedness":"right","quaternion":"XYZW"},
       "source":")" + source + "\"," + extra + "}";
}
} // namespace

int main() {
    Workspace tmp;
    robot(tmp.path);
    const auto glb = tmp.path / "arm.glb";
    const auto path = tmp.path / "arm.swasset.json";
    const auto standalone = inspectAsset(glb);
    require(standalone.vertices == 3 && standalone.triangles == 1 && standalone.drawnTriangles == 2 &&
            standalone.bounds && standalone.bounds->minimum == glm::vec3(2,1,0), "standalone shared geometry");
    auto external = validateAsset(tmp.path / "arm.gltf");
    require(external.valid && external.inspection.bounds && external.inspection.bounds->maximum == glm::vec3(3,2,0),
            "external BIN geometry");
    write(path, sidecar(R"("lods":[{"distance":10,"scene":1}],
       "sockets":[{"name":"tool","node":1,"translation":[1,0,0]}],
       "anchors":[{"name":"grab","translation":[0,1,0]}],
       "colliders":[{"name":"arm","node":1,"translation":[0,1,0],"type":"box","half_extents":[1,2,3]},
                    {"name":"guard","type":"capsule","radius":0.5,"height":1},
                    {"name":"shell","type":"triangle_mesh","mesh":0}],
       "physics":{"motion":"static","group":4,"mask":3,"friction":0.75,"trigger":true},
       "instances":[{"translation":[10,0,0]},{"translation":[-5,0,0],"scale":[-1,1,1]}],
       "required_features":["PNG16","KHR_texture_transform","lods"],
       "optional_features":["KHR_materials_clearcoat"],
       "budgets":{"max_instances":4,"max_vertices":3,"max_triangles":1,"max_drawn_triangles":4},
       "custom_properties":{"axis":"Z"})"));
    auto prefab = loadPrefab(path);
    require(prefab.assetId == "fixture:arm" && prefab.customProperties == R"({"axis":"Z"})", "lost identity/properties");
    require(prefab.selectScene(9.99f) == 0 && prefab.selectScene(10) == 1, "LOD boundary");
    const auto& root = prefab.instances.at(0);
    require(glm::vec3(prefab.sockets.at(0).world(prefab.scene, root)[3]) == glm::vec3(12,2,0), "rotated joint socket");
    require(glm::vec3(prefab.anchors.at(0).world(prefab.scene, root)[3]) == glm::vec3(10,1,0), "root anchor");
    require(glm::vec3(prefab.colliders.at(0).world(prefab.scene, root)[3]) == glm::vec3(13,1,0) &&
            prefab.colliders[0].halfExtents == glm::vec3(1,2,3) && prefab.colliders.at(1).radius == .5f &&
            prefab.colliders.at(2).mesh == 0 && prefab.physics.group == 4 && prefab.physics.mask == 3 &&
            prefab.physics.friction == .75f && prefab.physics.trigger, "collider data and alignment");
    auto stats = inspectAsset(prefab);
    require(stats.instances == 4 && stats.drawnTriangles == 4 && stats.vertices == 3 && stats.bounds &&
            stats.bounds->minimum == glm::vec3(-8,1,0) && stats.bounds->maximum == glm::vec3(13,2,0), "expanded bounds");
    require(std::ranges::any_of(stats.report, [](const auto& r) {
        return r.feature == "KHR_materials_clearcoat" && r.status == "unsupported";
    }), "unsupported optional feature not reported");
    auto far = instantiatePrefab(prefab, 10);
    require(far.size() == 2 && far[0].node == 3 && far[0].world[3].z == 5 && far[1].mirrored, "LOD root placement");
    prefab.scene.nodes.at(1).world[3].x += 2;
    require(prefab.sockets[0].world(prefab.scene, root)[3].x == 14, "socket used a stale bind pose");

    auto reject = [&](const std::string& extra, std::string_view reason) {
        write(path, sidecar(extra));
        auto result = validateAsset(path);
        require(!result.valid && result.error.find(reason) != std::string::npos, "unexpected contract validation result");
    };
    reject(R"("required_features":["KHR_materials_clearcoat"])", "unsupported required feature");
    reject(R"("budgets":{"max_geometry_bytes":1})", "max_geometry_bytes");
    reject(R"("scene":1,"lods":[{"distance":2,"scene":0}],"budgets":{"max_instances":1})", "max_instances");
    reject(R"("instances":[{},{}],"budgets":{"max_drawn_triangles":3})", "max_drawn_triangles");
    reject(R"("lods":[{"distance":1,"scene":0}])", "distinct");
    reject(R"("sockets":[{"name":"tip","node":4}])", "node index");
    reject(R"("instances":[{"rotation":[0,0,0,0]}])", "unit quaternion");
    reject(R"("colliders":[{"name":"ball","type":"sphere","radius":-1}])", "positive");
    reject(R"("physics":{"triger":true})", "triger");
    require(validateAsset(glb).valid, "adjacent bad sidecar must not invalidate GLB");
    fs::create_directory(tmp.path / "sub");
    const auto escape = tmp.path / "sub/arm.swasset.json";
    write(escape, sidecar(R"("anchors":[])", "../arm.glb"));
    require(!validateAsset(escape).valid, "accepted source outside sidecar directory");
}
