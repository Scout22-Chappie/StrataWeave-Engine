#pragma once
#include <array>
namespace omg::physics::vehicle {
// Rolling state at a committed, collision-free road handoff.
struct RollingState {
    struct Wheel { float omega{}, roll{}, steer{}, slip{}; };
    std::array<Wheel, 8> wheels{};
    float delay{}, rpm{};
    int gear{1};
};
} // namespace omg::physics::vehicle
