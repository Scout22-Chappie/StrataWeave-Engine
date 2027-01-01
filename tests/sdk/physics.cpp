#include <engine/physics/rigid_world.hpp>
#ifdef SW_TEST_STREAMING
#include <engine/physics/static_stream.hpp>
#endif
#ifdef SW_TEST_VEHICLES
#include <engine/physics/vehicle_dynamics.hpp>
#endif
#include <array>
#include <cmath>
#include <stdexcept>

namespace {
using namespace omg::physics;
using namespace omg::physics::rigid;
using D = glm::dvec3;
using V = glm::vec3;
constexpr Budget budget{64, 128, 384, 64};
const Gravity down(V{0, 0, -9.81f}), zero(V{0, 0, 0});

void check(bool ok, const char *message) {
    if (!ok)
        throw std::runtime_error(message);
}
template<class F> void rejected(F operation, const char *message) {
    try {
        operation();
    } catch (const std::invalid_argument &) {
        return;
    }
    throw std::runtime_error(message);
}
void transactions() {
    World world(2, budget);
    const auto ball = world.create({1, {{Ball{.5f}}}, {{0, 0, 10}}});
    const auto blocked = world.step(down, [](const Sweep &) { return Coverage::pending; });
    check(blocked.status == Status::waitingForCoverage && world.snapshot().bodies.front().current.center.z == 10,
          "coverage rejection advanced simulation");
    const auto moved = world.step(down, [](const Sweep &) { return Coverage::ready; });
    check(moved.status == Status::advanced && world.snapshot().bodies.front().current.center.z < 10,
          "committed body did not fall");
    const auto saved = world.save();
    world.configure({.125, 2});
    world.setPose(ball, {{12, 0, 0}});
    world.setFilter(ball, {Layer::trigger});
    check(world.step(zero).status == Status::advanced, "zero gravity step");
    const D origin{0, 0, 12};
    check(!world.raycast(origin, {0, 0, -1}, 4), "stale query proxy");
    world.restore(saved);
    const auto hit = world.raycast(origin, {0, 0, -2}, 4);
    check(hit && hit->handle == ball && world.revision() == 1 && world.schedule().fixedDelta == 1. / 60 &&
          hit->point.z == saved.snapshot().bodies[0].current.center.z + .5, "checkpoint query index or clock");
    check(world.step(down).status == Status::advanced, "checkpoint continuation");
    const auto next = *world.state(ball);
    world.restore(saved);
    check(world.step(down).status == Status::advanced && world.state(ball)->velocity == next.velocity &&
          world.state(ball)->current.center == next.current.center, "different replay result");
    world.destroy(ball);
    const auto other = world.create({1, {{Ball{.5f}}}, {{5, 5, 5}}});
    rejected([&] { world.restore(saved); }, "checkpoint resurrected expired handle");
    check(!world.alive(ball) && world.state(other)->current.center == D(5), "failed restore mutated world");
}
void queries() {
    const D origin{1.e9, -2.e9, 1.e9};
    World world(6, budget);
    const auto pair = world.create({19, {{Ball{.5f}, {-1, 0, 0}}, {Ball{.5f}, {1, 0, 0}}},
                                    {origin}, {}, {}, Motion::fixed, {Layer::core, 2, 4}});
    const auto sensor = world.create({8, {{Box{{2, 2, .1f}}}}, {origin + D(0, 0, 2)}, {}, {},
                                      Motion::fixed, {Layer::trigger}});
    const D start = origin + D(1, 0, 4), axis{0, 0, -1};
    const auto hit = world.raycast(start, axis, 4);
    check(hit && hit->handle == pair && hit->part == 1 && hit->distance == 3.5 && hit->normal.z == 1,
          "large-coordinate compound ray");
    const auto trigger = world.raycast(start, axis, 4, {.includeTriggers = true});
    check(trigger && trigger->handle == sensor && std::abs(trigger->distance - 1.9) < 1.e-6,
          "nearest trigger");
    check(!world.raycast(start, axis, 4, {.group = 2}) && !world.raycast(start, axis, 4, {.mask = 1}) &&
          !world.raycast(start, axis, 4, {.ignore = pair}) && !world.raycast(start, axis, 3.49),
          "query ignored filter or limit");
    const auto sphere = world.sphereCast(start, .25, axis, 5);
    const auto box = world.shapeCast(Box{{.2f, .2f, .25f}}, {start}, axis, 5);
    check(sphere && box && std::abs(sphere->distance - 3.25) < 1.e-4 &&
          std::abs(box->distance - 3.25) < 1.e-4 && sphere->normal.z > .999, "inflated cast distance");
    std::array<BodyHandle, 1> out;
    check(world.overlap(Box{{2, 2, 1}}, {origin}, out) == 1 && out[0] == pair,
          "compound overlap duplicates");
    check(world.overlap(Ball{3}, {origin}, out, {.includeTriggers = true}) == 2 && out[0] == sensor,
          "overlap truncation or ID order");
    const auto embedded = world.sphereCast(origin + D(1, 0, 0), .1, axis, 1);
    check(embedded && embedded->distance == 0 && embedded->handle == pair,
          "coincident sphere cast lacked a deterministic hit");
    const auto capsule = world.create({2, {{Capsule{.25f, 1}}}, {origin + D(5, 0, 0)}});
    const auto side = world.raycast(origin + D(3, 0, 0), {1, 0, 0}, 3);
    check(side && side->handle == capsule && side->distance == 1.75 && side->normal.x == -1,
          "capsule barrel ray");
    ConvexHull tetra({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}},
                     {{0, 2, 1}, {0, 1, 3}, {0, 3, 2}, {1, 2, 3}});
    const D center = origin + D(9, 0, 0);
    const auto hull = world.create({3, {{std::move(tetra)}}, {center}});
    const auto plane = world.raycast(center + D(0, 0, 2), axis, 2);
    check(plane && plane->handle == hull && std::abs(plane->distance - 1.75) < 1.e-6,
          "ray failed to clip hull planes");
    rejected([&] { (void)world.raycast(start, {}, 1); }, "zero direction accepted");
}
void contacts() {
    World world(4, budget);
    world.trackImpacts(true);
    world.create({1, {{Box{{2, 2, .5f}}}}, {{0, 0, -.5}}, {}, {}, Motion::fixed});
    const auto ball = world.create({2, {{Ball{.5f}}}, {{0, 0, .5}}, {0, 0, -1}});
    const auto gate = world.create({3, {{Box{{1, 1, .1f}}}}, {{0, 0, .6}}, {}, {}, Motion::fixed,
                                    {Layer::trigger, 2, 1}});
    check(world.step(down).status == Status::advanced && world.state(ball)->velocity.z > -.001f &&
          !world.impacts().empty() && world.impacts().front().impulse > 0 && !world.contacts().empty(),
          "missing support or impact");
    check(world.triggers().size() == 1 && world.triggers()[0].a == 2 && world.triggers()[0].b == 3 &&
          !world.triggers()[0].streamed && !world.impacts().front().continuous,
          "missing trigger pair");
    const auto saved = world.save();
    world.setFilter(gate, {Layer::trigger, 2, 0});
    check(world.step(down).status == Status::advanced && world.triggers().empty(), "filtered trigger");
    world.restore(saved);
    check(world.triggers().size() == 1 && !world.impacts().empty() && !world.contacts().empty(),
          "checkpoint lost published events");
}
void constraints() {
    World world(4, budget);
    world.configure({.01, 2, 8});
    const auto anchor = world.create({4, {{Ball{.1f}}}, {{0, 0, 3}}, {1, 0, 0}, {}, Motion::kinematic});
    const auto bob = world.create({5, {{Ball{.1f}}}, {{0, 0, 1}}});
    world.createJoint({1, anchor, bob, {}, {}, 2});
    for (int i = 0; i < 25; ++i)
        check(world.step(down).status == Status::advanced, "constraint step rejected");
    const auto a = world.state(anchor)->current.center, b = world.state(bob)->current.center;
    check(std::abs(glm::distance(a, b) - 2) < .001 && std::abs(a.x - .25) < 1.e-5,
          "distance drift or changed kinematic motion");
    world.destroyJoint(1);
    world.setPose(bob, {a - D(0, 0, 2)});
    world.createJoint({2, anchor, bob, {0, 0, -2}});
    check(world.step(down).status == Status::advanced &&
          glm::distance(world.state(bob)->current.center, world.state(anchor)->current.center - D(0, 0, 2)) < 1.e-5,
          "point anchor did not follow moving body");
    world.destroy(anchor);
    check(world.joints().empty(), "orphaned joint");
    const Gravity planet(D(0), 3);
    check(planet.at({2, 0, 0}) == V(-3, 0, 0), "planet acceleration");
    const float magnitude = 2;
    const Gravity custom([](const void *ctx, D p, V) { return V(0, p.z > 0 ? *static_cast<const float *>(ctx) : 0.f, 0); },
                         &magnitude);
    world.setVelocity(bob, {});
    check(world.step(custom).status == Status::advanced && std::abs(world.state(bob)->velocity.y - .02f) < 1.e-6f,
          "custom field did not integrate substeps");
}
#ifdef SW_TEST_STREAMING
void streaming() {
    StaticTable table(Grid{{-16, -16, -16}, 32, {1, 1, 1}}, 1);
    const WorldTriangle road[]{{{-12,-12,0}, {12,-12,0}, {12,12,0}, 1},
                               {{-12,-12,0}, {12,12,0}, {-12,12,0}, 2}};
    PagePair pages(1);
    const Command cmd = Mount{{0, 1}, cook({1, 71}, 1, {}, road)};
    check(seal(pages, {1, 1, {&cmd, 1}}) == Publish::accepted && commit(table, pages, 1) == Commit::applied,
          "triangle publication");
    const auto view = table.view();
    const auto hit = cast(view, WorldRay{{1, 0, 3}, {0, 0, -1}, 4});
    check(std::holds_alternative<Hit>(hit) && std::get<Hit>(hit).object == 71 &&
          std::abs(std::get<Hit>(hit).distance - 3) < 1.e-6, "triangle ray");
    World world(2, budget);
    const auto ball = world.create({2, {{Ball{.5f}}}, {{1, 0, .5}}});
    world.trackImpacts(true);
    const auto result = world.step(down, view);
    check(result.status == Status::advanced && result.staticPoints && world.contacts().front().streamed &&
          !world.impacts().empty() && world.impacts().front().streamed && world.impacts().front().b == 71,
          "static mesh support");
    world.destroy(ball);
#ifdef SW_TEST_VEHICLES
    vehicle::VehicleDynamics car(world, {3, vehicle::electricSedan(), {{0, 0, .54}}});
    check(car.step(down, view, {.throttle = .5f}) == Status::advanced && car.current().wheels[0].load > 0 &&
          car.current().velocity.x > 0, "vehicle suspension or traction");
#endif
}
#endif
} // namespace

int main() {
    transactions();
    queries();
    contacts();
    constraints();
#ifdef SW_TEST_STREAMING
    streaming();
#endif
}
