#include <engine/physics/rigid_world.hpp>

int main() {
    using namespace omg::physics;
    using namespace omg::physics::rigid;
    World world(2, Budget{64, 128, 384, 64});
    world.create({1, {{Ball{.5f}}}, {{0, 0, 10}}});
    const Gravity down(glm::vec3{0, 0, -9.81f});
    const auto blocked = world.step(down, [](const Sweep &) { return Coverage::pending; });
    if (blocked.status != Status::waitingForCoverage || world.snapshot().bodies.front().current.center.z != 10)
        return 1;
    const auto moved = world.step(down, [](const Sweep &) { return Coverage::ready; });
    return moved.status == Status::advanced && world.snapshot().bodies.front().current.center.z < 10 ? 0 : 2;
}
