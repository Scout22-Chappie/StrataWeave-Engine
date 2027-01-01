#include <engine/core/frame_clock.hpp>
#include <engine/physics/rigid_world.hpp>
#include <iostream>

int main() {
    using namespace omg::physics::rigid;
    World world(8, {32, 128, 384, 32});
    world.configure({1. / 120, 2});
    world.trackImpacts(true);
    world.create({1, {{Box{{5, 5, .25f}}}}, {{0, 0, -.25}}, {}, {}, Motion::fixed});
    for (int i = 0; i < 5; ++i)
        world.create({2u + unsigned(i), {{Ball{.35f}}}, {{i - 2., 0, 1. + i * .5}}});
    const Gravity gravity(glm::vec3(0, 0, -9.81f));
    const auto initial = world.save();
    double totalImpulse = 0;
    omg::FrameClock clock(world.schedule().fixedDelta);
    for (int frame = 0; frame < 90; ++frame) {
        const auto timing = clock.advance(1. / 60);
        for (unsigned tick = 0; tick < timing.fixedSteps; ++tick) {
            if (world.step(gravity).status != Status::advanced)
                return 1;
            for (const auto &impact : world.impacts())
                totalImpulse += impact.impulse;
        }
    }
    const auto hit = world.raycast({0, 0, 5}, {0, 0, -1}, 6);
    if (!hit || hit->id != 4 || hit->point.z < .65 || hit->point.z > .75 || totalImpulse <= 0)
        return 2;
    std::cout << "tick=" << world.revision() << " bodies=" << world.snapshot().bodies.size()
              << " impulse_Ns=" << totalImpulse << " hit=" << hit->id << " height_m=" << hit->point.z << '\n';
    world.restore(initial);
    const auto reset = world.raycast({0, 0, 5}, {0, 0, -1}, 6);
    return reset && reset->id == hit->id && reset->point.z > 2.3 && !world.revision() ? 0 : 3;
}
