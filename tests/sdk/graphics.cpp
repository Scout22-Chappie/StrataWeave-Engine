#include <engine/platform/window.hpp>
#include <engine/renderer/reference_mesh.hpp>
#include <engine/renderer/render_world.hpp>
#include <engine/rhi/device.hpp>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string_view>

namespace {
using Pixel = std::array<unsigned char, 3>;
Pixel center(omg::Device &device, const omg::Frame &frame) {
    auto path = std::filesystem::temp_directory_path() / ("sw-graphics-" + std::to_string(SDL_GetTicksNS()) + ".ppm");
    device.captureNext(path);
    if (!device.draw(frame)) throw std::runtime_error("offscreen draw skipped");
    std::ifstream input(path, std::ios::binary);
    std::string magic;
    unsigned w{}, h{}, maxValue{};
    input >> magic >> w >> h >> maxValue;
    if (magic != "P6" || w != 128 || h != 96 || maxValue != 255 || input.get() != '\n')
        throw std::runtime_error("invalid PPM capture");
    input.seekg((h / 2 * w + w / 2) * 3, std::ios::cur);
    Pixel pixel{};
    if (!input.read(reinterpret_cast<char *>(pixel.data()), pixel.size()))
        throw std::runtime_error("truncated PPM capture");
    input.close();
    std::filesystem::remove(path);
    return pixel;
}

glm::mat4 at(float z) { return glm::translate(glm::mat4(1), glm::vec3(0, 0, z)); }

int render(omg::Device &device) {
    omg::Frame frame;
    frame.setTriangle(true);
    if (!device.draw(frame)) return 2;
    frame.setTriangle(false);
    frame.eyeWorld = {0, 0, 4};
    frame.orthographic = true;
    frame.viewProjection = glm::orthoRH_ZO(-2.f, 2.f, 1.5f, -1.5f, .1f, 10.f) * at(-4);
    frame.clear = {};
    frame.light.intensity = 0;
    auto mesh = std::make_shared<omg::Mesh>(omg::triangleMesh());
    for (auto &vertex : mesh->vertices) {
        vertex.uv = {1.25f, .5f};
        vertex.metalRough = {2, 6}; // A legacy strand tag must not change PBR alpha.
    }
    mesh->finalize();
    auto tex = std::make_shared<omg::TextureImage>();
    tex->width = 2;
    tex->height = 1;
    tex->srgb = true;
    tex->wrapU = omg::TextureImage::Wrap::Mirror;
    tex->rgba = {255,255,255,0, 255,255,255,255};
    omg::Material blue{.baseColor = {}, .emissive = {0,0,1}, .model = omg::Material::Model::Pbr,
                       .albedoMap = tex, .alphaCutoff = .5f, .opacity = .5f};
    const omg::Material red{.baseColor = {}, .emissive = {1,0,0}, .model = omg::Material::Model::Pbr,
                            .alphaBlend = true, .opacity = .5f};
    auto green = red;
    green.emissive = {0,1,0};
    auto submit = [&](const omg::Material &m, float z) {
        omg::submitInstance(frame, {mesh}, at(z), {&m, 1});
    };
    submit(blue, -1);
    const auto solid = center(device, frame);
    if (solid[2] <= solid[0] || solid[2] <= solid[1] || device.stats().uploads != 1) return 4;
    frame.draws.front().material.opacity = .49f;
    const auto masked = center(device, frame);
    if (masked[2] >= solid[2] || device.stats().uploads != 0) return 5;

    frame.draws.clear();
    submit(red, 0);
    frame.draws.back().instances = std::make_shared<std::vector<glm::mat4>>(
        std::initializer_list<glm::mat4>{at(.5f), at(-.5f)});
    submit(green, 0);
    submit(blue, -1); // Opaque must run first even when submitted last.
    const auto mixed = center(device, frame);
    if (mixed[0] <= mixed[1] || mixed[1] <= mixed[2]) return 6;
    frame.draws.clear();
    submit(blue, -1);
    submit(red, -.5f);
    submit(green, 0);
    submit(red, .5f);
    if (mixed != center(device, frame)) return 7;

    const auto baseline = device.stats().deviceLocalBytes;
    auto optics = omg::OpticalSettings::off();
    optics.bloom = .05f;
    frame.setOptics(optics);
    if (!device.draw(frame) || device.stats().deviceLocalBytes <= baseline) return 8;
    frame.setOptics(omg::OpticalSettings::off());
    if (!device.draw(frame) || device.stats().deviceLocalBytes != baseline) return 9;
    std::weak_ptr<const omg::Mesh> lease = mesh;
    mesh.reset();
    frame.draws.clear();
    if (lease.expired() || !device.draw(frame) || !lease.expired() || device.stats().meshBytes) return 10;
    return 0;
}
} // namespace

int main() try {
    constexpr auto title = "SDK consumer";
    omg::Window window(title, 128, 96, false, true);
    if (std::string_view(SDL_GetWindowTitle(window.native())) != title) return 1;
    {
        omg::Device device(window.native(), true, omg::Presentation::Offscreen);
        if (const auto failure = render(device)) return failure;
    }
    return omg::Device::validationErrors() == 0 ? 0 : 3;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 11;
}
