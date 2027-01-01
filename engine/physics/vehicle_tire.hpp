#pragma once
#include "engine/physics/vehicle_dynamics.hpp"

namespace omg::physics::vehicle::detail {
VehicleInput controls(VehicleInput);
void validateStep(rigid::Schedule, RoadWeather);
struct Dynamics {
    Dynamics(rigid::World &, const Spawn &);
    void prepare(double dt);
    void publish(const rigid::State &);
    VehicleSpec spec;
    rigid::BodyHandle body;
    glm::mat3 inverse;
    VehicleInput input{};
    Wrench pending{}; // linear & angular impulses retained until a successful step
    Wrench pushes{};  // pedestrian impulses expire on any trial, including Pending
    VehicleSnapshot previous{}, current{}, trial{};
    float shiftDelay{}, nextDelay{};
    float reach{};
    bool restartRequested{};
    void updateReach();
};
struct DriveSplit {
    bool onRoad, brakeForShift;
    double pumpFraction{};
};
Coverage fluid(Dynamics &, const rigid::State &, const WaterQuery &, std::uint64_t tick, glm::vec3 gravity,
               Wrench &, double dt, DriveSplit &);
void ignition(Dynamics &, double dt);
std::optional<rigid::World::TrialMotion> solve(Dynamics &, const rigid::State &, const rigid::StaticView &,
                                               glm::vec3 gravity, RoadWeather, Wrench, double fixedDelta,
                                               const WaterQuery *, std::uint64_t tick);
} // namespace omg::physics::vehicle::detail
