#include <engine/platform/window.hpp>
#include <engine/renderer/reference_mesh.hpp>
#include <engine/renderer/render_world.hpp>
#include <engine/rhi/device.hpp>
#include <iostream>
#include <algorithm>
#include <array>
#include <chrono>
#include <string_view>

int main(int argc, char** argv) try {
    if (argc > 2 || (argc == 2 && std::string_view(argv[1]) != "--benchmark"))
        throw std::invalid_argument("usage: sw_minimal_scene [--benchmark]");
    constexpr int width = 640, height = 400;
    omg::Window window("Minimal Scene", width, height, false, true);
    {
        omg::Device device(window.native(), true, omg::Presentation::Offscreen);
        omg::Frame frame;
        frame.eyeWorld = {2.f, 1.7f, 4.5f};
        auto projection = glm::perspectiveRH_ZO(glm::radians(42.f), float(width) / height, .05f, 50.f);
        projection[1][1] *= -1.f;
        frame.viewProjection = projection * glm::lookAtRH(frame.eyeWorld, glm::vec3(0), glm::vec3(0, 1, 0));
        frame.light = omg::DirectionalLight::referenceLight();
        frame.lights.push_back({{2, 1, 1, 6}, {1.f, .62f, .34f, 12.f}, {0, -1, 0, -2}, {}});

        const omg::Geometry sphere{std::make_shared<omg::Mesh>(omg::sphereMesh(24))};
        const omg::Geometry plane{std::make_shared<omg::Mesh>(omg::planeMesh())};
        const omg::Material copper{.baseColor = {.83f, .35f, .14f}, .metallic = .84f,
                                   .roughness = .28f, .model = omg::Material::Model::Pbr};
        const omg::Material floor{.baseColor = {.15f, .21f, .26f}, .roughness = .72f,
                                  .model = omg::Material::Model::Pbr};
        omg::submitInstance(frame, sphere, glm::mat4(1), {&copper, 1});
        omg::submitInstance(frame, plane, glm::translate(glm::mat4(1), glm::vec3(0, -1, 0)), {&floor, 1}, false);
        device.captureNext("minimal.ppm");
        if (!device.draw(frame)) return 1;
        if (argc == 1) {
            const auto stats = device.stats();
            std::cout << "minimal.ppm: " << stats.draws << " draws, " << stats.deviceLocalBytes << " device-local bytes\n";
        } else {
            // Timestamps describe the previous completed submission. Warm the
            // steady-state path without a capture before collecting samples.
            for (int i = 0; i < 4; ++i) if (!device.draw(frame)) return 1;
            using Clock = std::chrono::steady_clock;
            std::array<double, 31> wall{}, gpu{};
            std::uint64_t peak{};
            for (std::size_t i = 0; i < wall.size(); ++i) {
                auto start = Clock::now();
                if (!device.draw(frame)) return 1;
                wall[i] = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
                const auto stats = device.stats();
                gpu[i] = stats.gpuMs;
                peak = std::max(peak, stats.deviceLocalBytes);
            }
            std::ranges::sort(wall);
            std::ranges::sort(gpu);
            std::cout << "{\"samples\":" << wall.size() << ",\"draw_wall_p50_ms\":" << wall[wall.size()/2]
                      << ",\"draw_calls\":" << device.stats().draws << ",\"peak_device_local_bytes\":" << peak
                      << ",\"gpu_p50_ms\":";
            if (gpu.front() < 0) std::cout << "null";
            else std::cout << gpu[gpu.size()/2];
            std::cout << "}\n";
        }
    }
    return omg::Device::validationErrors() ? 2 : 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 3;
}
