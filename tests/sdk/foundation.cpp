#include <engine/core/application.hpp>
#include <engine/scene/scene.hpp>
#include <engine/threading/task_system.hpp>
#include <stdexcept>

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
    return received == 4 ? 0 : 6;
}
