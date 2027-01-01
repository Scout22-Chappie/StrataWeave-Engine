#include "engine/physics/vehicle_tire.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace omg::physics::vehicle {
namespace detail {
VehicleInput controls(VehicleInput i) {
    if (!std::isfinite(i.steer) || !std::isfinite(i.throttle) || !std::isfinite(i.brake))
        throw std::invalid_argument("non-finite vehicle input");
    i.steer = std::clamp(i.steer, -1.f, 1.f);
    i.throttle = std::clamp(i.throttle, 0.f, 1.f);
    i.brake = std::clamp(i.brake, 0.f, 1.f);
    return i;
}
void validateStep(rigid::Schedule schedule, RoadWeather weather) {
    if (schedule.substeps != 1 || schedule.fixedDelta > 1. / 60. + 1.e-9)
        throw std::invalid_argument("vehicle step requires one tick <= 1/60s");
    auto fraction = [](float a) { return a >= 0 && a <= 1; };
    if (!std::isfinite(weather.wind.x) || !std::isfinite(weather.wind.y) || !std::isfinite(weather.wind.z) ||
        !fraction(weather.glaze) || !fraction(weather.wetness) || !fraction(weather.snow))
        throw std::invalid_argument("invalid road weather");
}
Dynamics::Dynamics(rigid::World &world, const Spawn &spawn) : spec(spawn.spec) {
    validate(spec);
    const auto half = spec.half;
    body = world.create(
        {spawn.id, {{rigid::Box{half}, {}, {1, 0, 0, 0}, spec.mass / (8 * half.x * half.y * half.z)}},
         spawn.pose, spawn.velocity, spawn.spin, rigid::Motion::dynamic, {}, {.55f, .34f, .23f}, true, false},
        spec.com);
    inverse = world.inverseInertia(body);
    updateReach();
    current.pose = spawn.pose;
    current.velocity = spawn.velocity;
    current.spin = spawn.spin;
    current.count = spec.count;
    current.driveType = spec.drive.type;
    current.rpm = spec.drive.idle;
    const float speed = (glm::conjugate(spawn.pose.rotation) * spawn.velocity).x;
    for (unsigned i = 0; i < spec.count; ++i)
        current.wheels[i].omega = speed / spec.wheels[i].radius;
    previous = current;
}
void Dynamics::prepare(double dt) {
    trial.controls = input;
    trial.driveType = spec.drive.type;
    trial.powerKW = 0;
    trial.signalSeconds = input.indicator != TurnSignal::off && current.controls.indicator == input.indicator
                              ? std::fmod(current.signalSeconds + dt, .8)
                              : 0.;
}
void Dynamics::publish(const rigid::State &state) {
    previous = current;
    current = trial;
    current.pose = state.current;
    current.velocity = state.velocity;
    current.spin = state.spin;
    pending = {};
    pushes = {};
    restartRequested = false;
    shiftDelay = nextDelay;
}
} // namespace detail

VehicleDynamics::VehicleDynamics(rigid::World &world, const Spawn &spawn)
    : world_(world), vehicle_(std::make_unique<detail::Dynamics>(world, spawn)) {}
VehicleDynamics::~VehicleDynamics() { world_.destroy(vehicle_->body); }
rigid::BodyHandle VehicleDynamics::chassis() const { return vehicle_->body; }
const VehicleSnapshot &VehicleDynamics::current() const { return vehicle_->current; }
StepStatus VehicleDynamics::step(const rigid::Gravity &gravity, const rigid::StaticView &view,
                                 VehicleInput input, RoadWeather weather, const WaterQuery *water) {
    const auto schedule = world_.schedule();
    detail::validateStep(schedule, weather);
    if (water && !*water)
        throw std::invalid_argument("empty water callback");
    auto &v = *vehicle_;
    v.input = detail::controls(input);
    v.trial = v.current;
    v.prepare(schedule.fixedDelta);
    const auto &body = *world_.state(v.body);
    auto motion = detail::solve(v, body, view, gravity.at(body.current.center, body.velocity), weather,
                                {}, schedule.fixedDelta, water, world_.revision());
    if (!motion) {
        world_.freeze();
        return StepStatus::waitingForCoverage;
    }
    const auto result = world_.step(gravity, view, {&*motion, 1});
    if (result.status == StepStatus::advanced)
        v.publish(body);
    return result.status;
}
} // namespace omg::physics::vehicle
