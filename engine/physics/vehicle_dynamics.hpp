#pragma once
#include "engine/physics/physics_space.hpp"
#include "engine/physics/static_stream.hpp"
#include "engine/physics/vehicle_spec.hpp"
#include "engine/physics/water_query.hpp"

namespace omg::physics::vehicle {
using StepStatus = rigid::Status;
enum class TurnSignal { off, left, right, hazard };
struct VehicleInput {
    float throttle{}, brake{}, steer{};
    bool handbrake{}, reverse{}, abs = true, tcs = true;
    bool headlights{}, neutral{};
    TurnSignal indicator{};
};
struct RoadWeather {
    float wetness{}, snow{}, glaze{};
    glm::vec3 wind{};
    // Optional material table indexed by chunk object and triangle feature.
    float (*grip)(BodyId, rigid::FeatureId) = nullptr;
};
enum class WheelContactState { airborne, rolling, limited };
struct WheelState {
    WheelContactState contact{};
    float compression{}, steer{}, omega{}, roll{}, slip{}, slipAngle{}, load{}, friction{};
    bool absActive{}, tcsActive{};
    float waterDepth{};
};
enum class EngineFault { none, flooded, isolated };
enum class RestartResult { none, restarted, submerged };
enum class RightingStatus {
    idle,
    queued,
    notOverturned,
    movingTooFast,
    waitingForCoverage,
    obstructed,
    active,
    completed
};
enum class OccupantState { Outside, OpeningToBoard, Seated, OpeningToExit };
struct SeatState {
    BodyId occupant{};
    OccupantState state = OccupantState::Outside;
    unsigned door{};
};
struct VehicleSnapshot {
    Pose pose{};
    glm::vec3 velocity{}, spin{};
    float rpm{};
    int gear = 1;
    bool brakeLights{}, reverseLights{};
    unsigned count{};
    std::array<WheelState, maxWheels> wheels{};
    EngineFault fault{};
    RestartResult restart{};
    float submergence{}, waterDepth{}, intakeDepth{}, thrust{};
    double exposure{};
    std::array<SeatState, maxSeats> seats{};
    std::array<float, maxDoors> doors{};
    std::optional<rigid::LocalGrid> grid;
    glm::dvec3 acceleration{}, angularAcceleration{};
    bool overturned{}, rightingActive{};
    RightingStatus righting = RightingStatus::idle;
    double invertedSeconds{};
    VehicleInput controls{};
    float powerKW{}; // delivered mechanical power at the driven wheels
    double signalSeconds{};
    Drive driveType{};
};
struct Wrench {
    glm::vec3 force{}, torque{};
};
struct Spawn {
    BodyId id;
    VehicleSpec spec;
    Pose pose;
    glm::vec3 velocity{}, spin{};
};
namespace detail { struct Dynamics; }
// One chassis and one world-step owner, without riders or door logic.
// World must outlive the controller. Do not remove its chassis separately.
class VehicleDynamics {
  public:
    VehicleDynamics(rigid::World &, const Spawn &);
    ~VehicleDynamics();
    rigid::BodyHandle chassis() const;
    const VehicleSnapshot &current() const;
    [[nodiscard]] StepStatus step(const rigid::Gravity &, const rigid::StaticView &, VehicleInput,
                                  RoadWeather = {}, const WaterQuery * = nullptr);

  private:
    rigid::World &world_;
    std::unique_ptr<detail::Dynamics> vehicle_;
};
} // namespace omg::physics::vehicle
