#include <engine/resources/gltf_character.hpp>
#include <engine/resources/gltf_scene.hpp>
#include <array>
#include <bit>
#include <fstream>
#include <random>
#include <stdexcept>

namespace {
void check(bool ok, const char* error) { if (!ok) throw std::runtime_error(error); }
void word(std::string& out, std::uint32_t n) {
    for (unsigned i = 0; i < 4; ++i) out += char(n >> (8*i));
}
std::string arm() {
    std::string bin;
    auto floats = [&](std::initializer_list<float> values) {
        for (float f : values) word(bin, std::bit_cast<std::uint32_t>(f));
    };
    floats({0,0,0, 2,0,0, 0,1,0});
    bin.append(12, '\0');
    for (int i = 0; i < 3; ++i) word(bin, 255);
    floats({1,0,0,0, 0,1,0,0, 0,0,1,0, -1,0,0,1});
    floats({0,2});
    floats({1,0,0, 1,4,0});
    floats({0,0,0, 0,0,1, 0,0,0});
    floats({0,1});
    word(bin,0); word(bin,1); word(bin,2);
    check(bin.size() == 212, "fixture byte count");
    std::string doc = R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,1]}],
      "nodes":[{"name":"arm","mesh":0,"skin":0,"weights":[0.75]},
               {"name":"hinge","translation":[1,0,0],"children":[2]},
               {"name":"socket","translation":[0,2,0]}],
      "skins":[{"skeleton":1,"joints":[1],"inverseBindMatrices":3}],
      "materials":[{"pbrMetallicRoughness":{"baseColorFactor":[0.2,0.5,0.7,1],"metallicFactor":0.6}}],
      "meshes":[{"weights":[0.25],"primitives":[{"attributes":{"POSITION":0,"JOINTS_0":1,"WEIGHTS_0":2},
       "indices":8,"material":0,"targets":[{"POSITION":6}]}]}],
      "animations":[{"name":"extend","samplers":[{"input":4,"output":5},{"input":4,"output":7}],
       "channels":[{"sampler":0,"target":{"node":1,"path":"translation"}},{"sampler":1,"target":{"node":0,"path":"weights"}}]}],
      "buffers":[{"byteLength":212}],"bufferViews":[{"buffer":0,"byteLength":212}],
      "accessors":[
       {"bufferView":0,"count":3,"type":"VEC3","componentType":5126,"min":[0,0,0],"max":[2,1,0]},
       {"bufferView":0,"byteOffset":36,"count":3,"type":"VEC4","componentType":5121},
       {"bufferView":0,"byteOffset":48,"count":3,"type":"VEC4","componentType":5121,"normalized":true},
       {"bufferView":0,"byteOffset":60,"count":1,"type":"MAT4","componentType":5126},
       {"bufferView":0,"byteOffset":124,"count":2,"type":"SCALAR","componentType":5126,"min":[0],"max":[2]},
       {"bufferView":0,"byteOffset":132,"count":2,"type":"VEC3","componentType":5126},
       {"bufferView":0,"byteOffset":156,"count":3,"type":"VEC3","componentType":5126,"min":[0,0,0],"max":[0,0,1]},
       {"bufferView":0,"byteOffset":192,"count":2,"type":"SCALAR","componentType":5126},
       {"bufferView":0,"byteOffset":200,"count":3,"type":"SCALAR","componentType":5125}]})";
    while (doc.size() % 4) doc += ' ';
    std::string glb;
    word(glb,0x46546c67); word(glb,2); word(glb,std::uint32_t(28+bin.size()+doc.size()));
    word(glb,std::uint32_t(doc.size())); word(glb,0x4e4f534a); glb += doc;
    word(glb,std::uint32_t(bin.size())); word(glb,0x004e4942); glb += bin;
    return glb;
}
}
int main() {
    namespace fs = std::filesystem;
    using namespace omg::asset;
    auto path = fs::temp_directory_path() / ("sw-hinge-" + std::to_string(std::random_device{}()) + ".glb");
    struct Cleanup { fs::path file; ~Cleanup() { std::error_code ec; fs::remove(file,ec); } } cleanup{path};
    std::ofstream(path, std::ios::binary) << arm();
    auto asset = loadGltfScene(path);
    check(asset.nodes.at(2).world[3] == glm::vec4(1,2,0,1) && asset.library.nodes.at(2).parent == 1, "socket hierarchy");
    check(asset.meshes.at(0).weights.at(0) == .25f && asset.nodes[0].weights.at(0) == .75f, "morph defaults and override");
    auto& p = asset.meshes[0].primitives.at(0);
    check(p.geometry.indices == std::vector<unsigned>{0,1,2} && p.geometry.vertices.at(1).position.x == 2, "indexed geometry");
    check(asset.materials.at(p.material).baseColor.g == .5f && loadMaterial(path).metallic == .6f, "material binding");
    check(asset.skins.at(0).joints.at(0) == 1 && asset.skins[0].inverseBindMatrices.at(0)[3].x == -1, "skin mapping");
    check(loadSkinnedMesh(path).primitives[0].influences.at(0).weights.at(2).x == 1.f, "normalized joint stream");
    evaluateScene(asset,0,1.f);
    auto instance = instantiateScene(asset).at(0);
    check(asset.nodes[0].weights[0] == .5f && asset.nodes[2].world[3].y == 4, "animation channels");
    check(worldVertex(asset,instance,p,1).position == glm::vec3(2,2,.5f) && instance.bounds.maximum == glm::vec3(2,3,.5f), "skinned morph bounds");
    auto lib = loadAnimationLibrary(path);
    check(lib.clips.at(0).name == "extend" && lib.inverseBindMatrices.at(0)[3].x == -1, "animation library");
    auto character = omg::loadGltfCharacter(path);
    auto mesh = omg::evaluateGltf(character.primitives.at(0), std::array{.25f});
    check(mesh.vertices.at(1).position == glm::vec3(2,0,.25f) && character.jointOrigins.at(0).x == 1 &&
          character.library.nodes.at(0).weights.at(0) == .75f && character.primitives[0].material.baseColor.b == .7f,
          "legacy character conversion");
    check(omg::animation::loadLibrary(path).clips.at(0).duration == 2, "legacy file adapter");
}
