#include <engine/resources/gltf_scene.hpp>
#include <array>
#include <cmath>
#include <fstream>
#include <random>
#include <stdexcept>

namespace {
void check(bool ok, const char* error) { if (!ok) throw std::runtime_error(error); }
namespace fs = std::filesystem;
struct Fixture {
    fs::path dir = fs::temp_directory_path() / ("sw-assembly-" + std::to_string(std::random_device{}()));
    fs::path path = dir / "scene.gltf";
    Fixture() {
        check(fs::create_directory(dir), "create fixture");
        // Interleaved position and UV, sparse override of vertex 2, alignment padding.
        constexpr float vertices[]{0,0,0,0,0, 1,0,0,1,0, 0,0,0,0,1};
        constexpr float patch[]{0,2,0};
        std::ofstream file(dir / "arm data.bin", std::ios::binary);
        file.write(reinterpret_cast<const char*>(vertices),sizeof vertices).write("\2\0\0\0",4)
            .write(reinterpret_cast<const char*>(patch),sizeof patch);
        constexpr unsigned char pixels[]{137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,2,0,0,0,1,8,6,0,0,0,244,34,127,138,0,0,0,17,73,68,65,84,120,156,99,104,112,80,248,255,191,129,161,1,0,17,128,3,223,64,250,160,39,0,0,0,0,73,69,78,68,174,66,96,130};
        std::ofstream(dir/"paint.png", std::ios::binary).write(reinterpret_cast<const char*>(pixels),sizeof pixels);
    }
    ~Fixture() { std::error_code ec; fs::remove_all(dir,ec); }
    void save(const std::string& doc) { std::ofstream(path, std::ios::binary) << doc; }
};
}
int main() {
    using namespace omg::asset;
    Fixture fixture;
    std::string doc = R"({"asset":{"version":"2.0"},"scene":1,"scenes":[{"nodes":[2]},{"nodes":[0,2]}],
      "extensionsUsed":["KHR_lights_punctual","KHR_texture_transform","EXT_mesh_gpu_instancing","VENDOR_surface"],
      "extensions":{"KHR_lights_punctual":{"lights":[{"type":"spot","intensity":3}]}},
      "nodes":[{"translation":[1,2,3],"children":[1],"camera":0},
               {"mesh":0,"matrix":[-2,0,0,0,0,3,0,0,0,0,1,0,1,0,0,1],"extras":{"socket":true}},
               {"mesh":0,"extensions":{"EXT_mesh_gpu_instancing":{"attributes":{"TRANSLATION":2}},"KHR_lights_punctual":{"light":0}}}],
      "cameras":[{"type":"perspective","perspective":{"yfov":1,"znear":0.1}}],
      "meshes":[{"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_1":1},"material":0},{"attributes":{"POSITION":0},"material":1}]}],
      "materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0,"texCoord":1,"extensions":{"KHR_texture_transform":{"offset":[0.5,0]}}},
                    "metallicRoughnessTexture":{"index":0,"texCoord":1}},"emissiveTexture":{"index":1,"texCoord":1},"alphaMode":"BLEND","doubleSided":true},
                   {"alphaMode":"MASK","extensions":{"VENDOR_surface":{"clear":0.7}}}],
      "images":[{"uri":"paint.png"},{"uri":"data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAIAAAABEAYAAACksqPJAAAAGUlEQVR4nGNoaHBwUFD4/////4YGBoaGBgBCDwe9UToCtwAAAABJRU5ErkJggg=="}],
      "textures":[{"source":0,"sampler":0},{"source":1,"sampler":0}],"samplers":[{"wrapS":33648,"wrapT":33071,"magFilter":9728}],
      "buffers":[{"uri":"arm%20data.bin","byteLength":76},{"uri":"data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAQAAAAAAAAAAA","byteLength":24}],
      "bufferViews":[{"buffer":0,"byteLength":60,"byteStride":20},{"buffer":0,"byteOffset":60,"byteLength":1},
                     {"buffer":0,"byteOffset":64,"byteLength":12},{"buffer":1,"byteLength":24}],
      "accessors":[{"bufferView":0,"count":3,"componentType":5126,"type":"VEC3","min":[0,0,0],"max":[1,2,0],
                    "sparse":{"count":1,"indices":{"bufferView":1,"componentType":5121},"values":{"bufferView":2}}},
                   {"bufferView":0,"byteOffset":12,"count":3,"componentType":5126,"type":"VEC2"},
                   {"bufferView":3,"count":2,"componentType":5126,"type":"VEC3"}]})";
    fixture.save(doc);
    auto scene = loadGltfScene(fixture.path);
    auto instances = instantiateScene(scene);
    check(scene.meshes.size() == 1 && instances.size() == 3 && instances[0].mesh == instances[2].mesh, "shared mesh");
    check(instantiateScene(scene,0).size() == 2 && instances[2].bounds.maximum == glm::vec3(5,2,0), "scene selection and instance transform");
    auto& p = scene.meshes[0].primitives.at(0);
    check(p.uv1.at(2).y == 1 && p.geometry.indices[2] == 2 && p.geometry.vertices[2].position.y == 2, "sparse/interleaved attributes");
    auto vertex = worldVertex(scene, instances[0], p, 1);
    check(instances[0].mirrored && vertex.position == glm::vec3(0,2,3) && vertex.normal.z == 1 && vertex.tangent.w == -1 &&
          instances[0].bounds.maximum == glm::vec3(2,8,3), "mirrored tangent and bounds");
    auto& m = scene.materials.at(p.material);
    check(m.alphaMode == "BLEND" && m.doubleSided && m.albedo.uv == 1 && m.albedo.sample({.25f,0}).r == 1, "texture transform");
    check(std::abs(m.albedo.sample({1.25f,0}).r - .21586f) < 1e-4f && std::abs(m.metallicRoughness.sample({.25f,0}).r - 128.f/255) < 1e-5f, "sRGB vs linear, mirrored repeat");
    check(m.emission.image->floating() && std::abs(m.emission.sample({.25f,0}).r - .21586f) < 1e-4f, "16-bit emission");
    check(scene.nodes[0].camera == 0 && scene.cameras.at(0).nearPlane == .1f && scene.lights.at(scene.nodes[2].light).intensity == 3, "camera and light bindings");
    check(scene.dependencies.size() == 2 && scene.nodes[1].extras.find("socket") != std::string::npos &&
          scene.materials[1].extensions.find("clear") != std::string::npos && scene.report.back().status == "preserved", "extension and dependency report");
    check(loadStaticMesh(fixture.path).primitives.at(1).material == 1, "second material binding");
    auto invalid = [&](std::string from, std::string to, std::string reason) {
        auto broken = doc;
        broken.replace(broken.find(from),from.size(),to);
        fixture.save(broken);
        try { (void)loadGltfScene(fixture.path); }
        catch (const std::runtime_error& e) { check(std::string(e.what()).find(reason) != std::string::npos, e.what()); return; }
        throw std::runtime_error("invalid asset accepted");
    };
    invalid("\"scene\":1", "\"extensionsRequired\":[\"KHR_draco_mesh_compression\"]", "unsupported required");
    invalid("\"children\":[1]", "\"children\":[0]", "cycle");
    invalid("\"byteLength\":60", "\"byteLength\":36", "outside bufferView");
    invalid("arm%20data.bin", "https://invalid.invalid", "invalid file URI");
    invalid("\"material\":1", "\"material\":2", "reference out of range");
}
