#pragma once

#include "engine/renderer/render_graph.hpp"
#include <cstdint>
#include <filesystem>
#include <memory>

struct SDL_Window;

namespace omg {
struct Frame;
enum class Presentation { Window, Offscreen };
struct RenderStats {
    double gpuMs{-1}, shadowMs{-1}, opaqueMs{-1}, submitMs{}, uploadMs{};
    std::uint64_t allocatedBytes{};
    std::uint64_t meshBytes{};
    // Explicit device-local scene allocations, excluding swapchain,
    // host staging buffers, and opaque allocations inside the driver.
    std::uint64_t deviceLocalBytes{};
    unsigned uploads{};
    std::uint64_t skinUploadBytes{}, paletteBytes{};
    double transferMs{-1}, toneMs{-1};
    std::array<double, opticalCount> opticalMs{};
    unsigned draws{}, visible{}, culled{};
};

// Main-thread owner. The window must outlive the device.
class Device {
  public:
    // Empty selects shaders/ beside the executable. Resolve once per device,
    // including all lazy variants, swapchain rebuilds and manifest reloads.
    Device(SDL_Window *window, bool validation, Presentation = Presentation::Window,
           const std::filesystem::path &shaderRoot = {});
    ~Device();
    Device(const Device &) = delete;
    Device &operator=(const Device &) = delete;

    // A thrown exception requires device teardown. False is a recoverable skip.
    bool draw(const Frame &frame);
    [[nodiscard]] RenderStats stats() const;
    void resize();
    void captureNext(std::filesystem::path ppm);
    [[nodiscard]] double gpuMilliseconds() const;
    [[nodiscard]] static unsigned validationErrors();

  private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace omg
