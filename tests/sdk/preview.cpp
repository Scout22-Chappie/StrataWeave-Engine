#include <engine/resources/preview.hpp>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <numbers>
#include <png.h>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace omg::asset;
using Pixel = std::array<std::uint8_t, 3>;
constexpr unsigned size = 31;
constexpr unsigned center = 15 * size + 15;

void require(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}

struct Capture {
    std::filesystem::path dir = std::filesystem::temp_directory_path() /
                                ("sw-preview-" + std::to_string(std::random_device{}()));
    std::filesystem::path file = dir / "capture.png";
    Capture() { require(std::filesystem::create_directory(dir), "create preview test directory"); }
    ~Capture() {
        std::error_code ignored;
        std::filesystem::remove_all(dir, ignored);
    }

    template<class T> std::vector<T> decode(unsigned format) const {
        std::ifstream input(file, std::ios::binary);
        const std::vector<char> bytes(std::istreambuf_iterator<char>(input), {});
        std::vector<T> pixels(size * size);
        png_image image{};
        image.version = PNG_IMAGE_VERSION;
        require(png_image_begin_read_from_memory(&image, bytes.data(), bytes.size()), "preview is not PNG");
        const bool expected = image.width == size && image.height == size && image.format == format;
        const bool ok = expected && png_image_finish_read(&image, nullptr, pixels.data(), 0, nullptr);
        png_image_free(&image);
        require(ok, "incorrect preview dimensions, format or data");
        return pixels;
    }
    std::vector<Pixel> operator()(const SceneAsset &s, std::string_view pass = "frame", unsigned scene = none) const {
        renderPreview(s, file, pass, size, size, scene);
        return decode<Pixel>(PNG_FORMAT_RGB);
    }
};

TextureBinding texture(unsigned width, std::vector<std::uint8_t> bytes, bool srgb = false) {
    auto image = std::make_shared<omg::TextureImage>();
    image->width = width;
    image->height = 1;
    image->rgba = std::move(bytes);
    image->srgb = srgb;
    image->validate();
    TextureBinding result;
    result.texture = 0;
    result.image = std::move(image);
    result.minFilter = result.magFilter = 9728;
    return result;
}

SceneAsset scene() {
    SceneAsset s;
    s.scenes.resize(2);
    s.scenes[0].roots = {0, 1, 2, 3};
    s.scenes[1].roots = {0};
    s.nodes.resize(5);
    s.nodes[3].camera = 0;
    auto &camera = s.cameras.emplace_back();
    camera.orthographic = true;
    camera.xmag = camera.ymag = 1;
    camera.nearPlane = 1;
    camera.farPlane = 5;
    for (unsigned i = 0; i < 3; ++i) {
        auto &node = s.nodes[i];
        node.mesh = i;
        node.world[3].z = node.local[3].z = -2.f - i;
        auto &m = s.materials.emplace_back();
        m.unlit = true;
        m.baseColor = i == 0 ? glm::vec4(1, 0, 0, 1) : i == 1 ? glm::vec4(0, 0, 1, 1) : glm::vec4(0, 1, 0, 1);
        auto &p = s.meshes.emplace_back().primitives.emplace_back();
        p.material = i;
        p.uv1.assign(4, glm::vec2(.25f, .5f));
        for (glm::vec2 xy : {glm::vec2(-1, -1), glm::vec2(1, -1), glm::vec2(1, 1), glm::vec2(-1, 1)}) {
            auto &vertex = p.geometry.vertices.emplace_back();
            vertex.position = glm::vec3(xy * .8f, 0);
            vertex.normal = {0, 0, 1};
            vertex.uv = {.75f, .5f};
        }
        p.geometry.indices = {0, 1, 2, 0, 2, 3};
        p.geometry.finalize();
    }
    return s;
}

void passes(const Capture &capture) {
    auto s = scene();
    const auto frame = capture(s);
    require(frame[center] == Pixel{255, 0, 0} && frame.front() == Pixel{}, "nearest opaque quad or background");
    require(capture(s, "normal")[center] == Pixel{128, 128, 255}, "world normal");
    require(capture(s, "object_id")[center] == Pixel{1, 0, 0}, "nearest object ID");
    renderPreview(s, capture.file, "depth", size, size);
    const auto depth = capture.decode<png_uint_16>(PNG_FORMAT_LINEAR_Y);
    require(std::abs(int(depth[center]) - 49152) <= 1 && depth.front() == 0, "linear 16-bit depth");
    s.nodes[3].world[3].x = 5;
    require(capture(s, "object_id")[center] == Pixel{}, "camera world transform");
    require(capture(s, "object_id", 1)[center] == Pixel{1, 0, 0}, "selected scene auto-fit");
    s.nodes[3].world[3].x = 0;
    s.scenes[1].roots = {1};
    renderPreview(s, instantiateScene(s, 1), capture.file, "frame", size, size);
    require(capture.decode<Pixel>(PNG_FORMAT_RGB)[center] == Pixel{0, 0, 255}, "explicit instance selection");
    s.nodes.resize(257);
    s.nodes[256] = s.nodes[0];
    s.scenes[0].roots = {256, 3};
    require(capture(s, "object_id")[center] == Pixel{1, 1, 0}, "24-bit node ID must not truncate at 255");
}

void transparency(const Capture &capture) {
    auto s = scene();
    auto &p = s.meshes[0].primitives[0];
    p.alpha.assign(4, .25f);
    s.materials[0].alphaMode = "MASK";
    require(capture(s, "object_id")[center] == Pixel{2, 0, 0}, "cutout vertex alpha must not write depth");
    p.alpha.assign(4, .5f);
    s.materials[0].alphaMode = s.materials[1].alphaMode = "BLEND";
    s.materials[1].baseColor.a = .5f;
    require(capture(s)[center] == Pixel{188, 137, 137}, "linear blending or shared-edge double hit");
    for (auto &v : p.geometry.vertices) v.position.z = v.position.x - 1;
    p.geometry.finalize();
    const auto pixels = capture(s);
    require(pixels[center - 8] == Pixel{137, 137, 188} && pixels[center + 8] == Pixel{188, 137, 137},
            "intersecting translucent surfaces need per-pixel ordering");
    s.nodes[2].world[3].z = -1.5f;
    require(capture(s)[center] == Pixel{0, 255, 0}, "opaque geometry occludes transparent layers");
}

void materials(const Capture &capture) {
    auto s = scene();
    auto &m = s.materials[0];
    m.baseColor = glm::vec4(1);
    m.albedo = texture(2, {255, 0, 0, 255, 0, 128, 0, 255}, true);
    m.albedo.uv = 1;
    m.albedo.offset.x = .5f;
    require(capture(s)[center] == Pixel{0, 128, 0}, "UV1, texture transform and sRGB conversion");
    m.normal = texture(1, {255, 128, 128, 255});
    s.nodes[0].world[0].x = -1;
    const auto n = capture(s, "normal")[center];
    require(n[0] == 0 && n[1] >= 127 && n[1] <= 129 && n[2] >= 127 && n[2] <= 129,
            "mirrored face and tangent-space normal");
    auto &indices = s.meshes[0].primitives[0].geometry.indices;
    indices = {2, 1, 0, 3, 2, 0};
    require(capture(s, "object_id")[center] == Pixel{2, 0, 0}, "backface culling");
    m.doubleSided = true;
    require(capture(s, "normal")[center][0] == 255, "back side must reverse mapped normal");
}

void lighting(const Capture &capture) {
    auto s = scene();
    s.nodes[4].light = 0;
    s.scenes[0].roots.push_back(4);
    auto &l = s.lights.emplace_back();
    l.type = "directional";
    l.color = {1, 0, 0};
    auto &m = s.materials[0];
    m.unlit = false;
    m.baseColor = glm::vec4(1);
    m.occlusion = m.metallicRoughness = texture(1, {0, 255, 0, 255});
    m.emissive = glm::vec3(.25f);
    m.emission = texture(1, {0, 0, 255, 255}, true);
    const Pixel lit = capture(s)[center];
    require(lit[0] > 140 && lit[0] < 160 && lit[1] == 0 && lit[2] == 137, "PBR dielectric, AO and emission");
    m.metallicRoughness = texture(1, {0, 255, 255, 255});
    require(capture(s)[center][0] < 90, "metallic channel");
    m.metallicRoughness = texture(1, {0, 128, 255, 255});
    require(capture(s)[center][0] > 240, "roughness channel");
    l.type = "point";
    l.range = 1;
    require(capture(s)[center] == Pixel{0, 0, 137}, "point light range");
    l.range = 0;
    const auto point = capture(s)[center];
    require(point[0] > 135 && point[0] < 165, "point inverse-square falloff");
    l.type = "spot";
    require(capture(s)[center] == point, "lit spot center");
    s.nodes[4].world[2].z = -1;
    require(capture(s)[center][0] == 0, "spot cone exclusion");
}

void perspective(const Capture &capture) {
    auto s = scene();
    s.scenes[0].roots = {0, 3};
    auto &camera = s.cameras[0];
    camera.orthographic = false;
    camera.yfov = std::numbers::pi_v<float> / 2;
    camera.farPlane = 0;
    s.materials[0].baseColor = glm::vec4(1);
    auto &p = s.meshes[0].primitives[0];
    auto &v = p.geometry.vertices;
    v.resize(3);
    p.uv1.resize(3);
    v[0].position = {-1, -1, 0};
    v[1].position = {1, -1, 0};
    v[2].position = {0, 2, -2};
    v[0].albedo = v[1].albedo = {0, 0, 1};
    v[2].albedo = {1, 0, 0};
    p.geometry.indices = {0, 1, 2};
    p.geometry.subsets.clear();
    p.geometry.finalize();
    const auto pixel = capture(s)[center];
    require(pixel == Pixel{156, 0, 213}, "perspective-correct color weights");
    v[2].position = {0, 1, 3};
    p.geometry.finalize();
    const auto ids = capture(s, "object_id");
    require(ids[center] == Pixel{} && ids[center + 6 * size] == Pixel{1, 0, 0}, "near-plane triangle clipping");
}
} // namespace

int main() {
    const Capture capture;
    passes(capture);
    transparency(capture);
    materials(capture);
    lighting(capture);
    perspective(capture);
}
