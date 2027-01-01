#include <engine/platform/window.hpp>
#include <engine/renderer/frame.hpp>
#include <engine/rhi/device.hpp>
#include <string_view>

int main() {
    constexpr auto title = "SDK consumer";
    omg::Window window(title, 128, 96, false, true);
    if (std::string_view(SDL_GetWindowTitle(window.native())) != title) return 1;
    {
        omg::Device device(window.native(), true, omg::Presentation::Offscreen);
        omg::Frame frame;
        frame.setTriangle(true);
        if (!device.draw(frame)) return 2;
    }
    return omg::Device::validationErrors() == 0 ? 0 : 3;
}
