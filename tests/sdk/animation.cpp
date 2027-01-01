#include <engine/animation/player.hpp>
#ifndef SW_NO_HUMANOID
#include <engine/animation/humanoid.hpp>
#endif
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace {
using namespace omg::animation;
void check(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}
bool near(float a, float b) { return std::abs(a - b) < 1.e-5f; }
void invalid(auto &&operation, const char *message) {
    try {
        operation();
    } catch (const std::invalid_argument &) {
        return;
    }
    throw std::runtime_error(message);
}
Channel turn(unsigned node) {
    return {node, Path::rotation, Interpolation::linear, {0, 1},
            {{0, 0, 0, 1}, {0, 0, .70710678f, .70710678f}}, 0, {}};
}
Channel moveX(unsigned node, float distance) {
    return {node, Path::translation, Interpolation::linear, {0, 1},
            {{0, 0, 0, 0}, {distance, 0, 0, 0}}, 0, {}};
}
#ifndef SW_NO_HUMANOID
void humanoid() {
    // The directory importer must not be pulled into this Animation-only consumer.
    Library target;
    const char *names[]{"Hips", "Neck", "Head", "LeftArm", "LeftForeArm", "LeftUpLeg", "LeftLeg", "LeftFoot",
                        "RightArm", "RightForeArm", "RightUpLeg", "RightLeg", "RightFoot"};
    const glm::vec3 offsets[]{{0, 1, 0}, {0, .6f, 0}, {0, .2f, 0}, {.3f, .5f, 0}, {.4f, 0, 0},
                              {.2f, 0, 0}, {0, -.5f, 0}, {0, -.5f, 0}, {-.3f, .5f, 0}, {-.4f, 0, 0},
                              {-.2f, 0, 0}, {0, -.5f, 0}, {0, -.5f, 0}};
    for (unsigned i = 0; i < std::size(names); ++i)
        target.nodes.push_back({names[i], parent(i), {offsets[i]}, {}});
    for (unsigned i = 0; i <= unsigned(Action::seated); ++i)
        target.clips.push_back({std::string(name(Action(i))), 1, {turn(3)}, {}});
    MotionBank bank(std::move(target));
    std::vector<Transform> workspace(bank.workspace());
    check(near(bank.pose(Action::walk, .5f, workspace)[3].rotation.z, .38268343f), "humanoid arm rotation");
    MotionGraph graph(std::move(bank));
    check(near(graph.update(State::standing, 0, .25f)[3].rotation.z, .19509032f), "humanoid graph playback");
}
#endif
void morph() {
    Channel weights{0, Path::weights, Interpolation::cubicSpline, {0, 2}, {}, 5,
                    {0,0,0,0,0, 0,1,2,3,4, 2,0,0,0,0,
                     1,0,0,0,0, 1,2,3,4,5, 0,0,0,0,0}};
    std::array<float, 5> out{};
    sampleWeights(weights, 1, out);
    check(near(out[0], .75f) && near(out[4], 4.5f), "morph cubic stride or tangent units");
    sampleWeights(weights, 3, out);
    check(out[4] == 5, "cubic endpoint picks value, not tangent");
    weights.interpolation = Interpolation::step;
    weights.weights = {0,1,2,3,4, 1,2,3,4,5};
    sampleWeights(weights, 1, out);
    check(out[4] == 4, "step morph interpolation");
    weights.interpolation = Interpolation::linear;
    Clip clip{"expression", 2, {weights}, {}};
    Transform local[1];
    std::vector<float> faces[]{std::vector<float>(5)};
    sample(clip, 1, local, faces);
    check(near(faces[0][3], 3.5f), "node-indexed weights");
    weights.weights.pop_back();
    invalid([&] { sampleWeights(weights, 0, out); }, "truncated morph accepted");
}
void assembly() {
    // Untyped transform nodes, out-of-order parents, more nodes than the humanoid profile.
    std::vector<Node> nodes(61);
    nodes[0] = {"tool_socket", 60, {{2, 0, 0}}, {}};
    nodes[60] = {"elbow", 59, {}, {}};
    nodes[59] = {"base", -1, {{2, 0, 0}}, {}};
    const SkeletonDefinition robot(std::move(nodes));
    const Clip clips[]{{"tighten", 1, {turn(60)}, {}}};
    AnimationStateMachine machine;
    machine.states = {{"weld", {{0}}, 1, false}};
    AnimationPlayer player(robot, clips, std::move(machine));
    std::vector<glm::mat4> world(61);
    robot.worldMatrices(player.update(2).local, world);
    check(near(world[0][3].x, 2) && near(world[0][3].y, 2), "mechanical socket world transform");
    const SkeletonDefinition other({{"gripper", -1, {{3, 0, 0}}, {}}, {"unchanged", -1, {{0, 4, 0}}, {}}});
    RetargetProfile profile(robot, other, {{60, 0, 2}});
    auto pose = player.pose();
    pose.local[60].translation.x = .75f;
    Transform transferred[2];
    profile.apply(pose.local, transferred);
    check(near(transferred[0].translation.x, 4.5f) && near(transferred[0].rotation.z, .70710678f) &&
          near(transferred[1].translation.y, 4), "bind-relative retarget");
    invalid([] { SkeletonDefinition cyclic({{"a", 1, {}, {}}, {"b", 0, {}, {}}}); }, "parent cycle accepted");
}
void quadruped() {
    const SkeletonDefinition rig({{"body", -1, {}, {}}, {"fl", 0, {}, {}}, {"fr", 0, {}, {}},
                                  {"rl", 0, {}, {}}, {"rr", 0, {}, {}}, {"paw", 1, {}, {.25f}}});
    const Clip clips[]{
        {"rest", 1, {}, {}},
        {"bound", 1, {moveX(1, 4), moveX(2, -4), moveX(3, -4), moveX(4, 4)}, {}},
        {"reach", 1, {moveX(1, 8), moveX(2, 8), {5, Path::weights, Interpolation::linear, {0, 1}, {}, 1, {0, 1}}}, {}},
        {"twist", 1, {turn(1)}, {}}};
    AnimationStateMachine machine;
    machine.states = {{"pounce", {{0, 0}, {1, 10}}}, {"sleep", {{0}}}};
    machine.transitions = {{"pounce", "sleep", .5f}};
    machine.layers = {{2, .5f, BoneMask::subtree(rig, 1)}, {3, 1, {}}};
    AnimationPlayer player(rig, clips, std::move(machine));
    const auto &p = player.update(.5f, 5);
    check(near(p.local[1].translation.x, 2.5f) && near(p.local[2].translation.x, -1) &&
          near(p.local[3].translation.x, -1) && near(p.local[4].translation.x, 1), "masked diagonal gait");
    check(near(p.local[1].rotation.z, .38268343f) && near(p.weights[5][0], .375f), "layered rotation and paw morph");
    player.setLayerWeight(0, 0);
    player.transition("sleep");
    check(near(player.update(.25f).local[1].translation.x, .5f), "crossfade source");
    check(near(player.update(.25f).local[1].translation.x, 0) && near(player.pose().weights[5][0], .25f), "restore rest weights");
    invalid([&] { player.transition("pounce"); }, "forbidden transition accepted");
}
void traversal() {
    const SkeletonDefinition rig({{"base", -1, {}, {}}});
    const Clip clips[]{{"curve", 1, {moveX(0, 1), turn(0)}, {{0, "start"}, {.25f, "left"}, {.75f, "right"}}}};
    AnimationStateMachine machine;
    machine.states = {{"drive", {{0}}}};
    AnimationPlayer attached(rig, clips, machine);
    check(near(attached.update(.25f).local[0].translation.x, .25f), "preserve root motion");
    machine.rootMotion = RootMotionPolicy::remove;
    AnimationPlayer stationary(rig, clips, machine);
    check(near(stationary.update(.5f).local[0].rotation.z, 0) && near(stationary.rootMotion().translation.x, 0),
          "remove root motion");
    machine.rootMotion = RootMotionPolicy::extract;
    AnimationPlayer extracted(rig, clips, machine);
    extracted.setSpeed(2);
    extracted.update(1);
    const auto delta = extracted.rootMotion();
    check(near(delta.translation.x, 1) && near(delta.translation.y, 1) && near(delta.rotation.z, 1),
          "compose turning root motion across two cycles");
    const std::string_view events[]{"left", "right", "start", "left", "right", "start"};
    check(std::ranges::equal(extracted.events(), events), "multi-cycle event order");
    check(near(extracted.update(.125f).local[0].translation.x, 0) && near(extracted.rootMotion().translation.x, .25f),
          "root extraction leaves rest pose");
    extracted.setSpeed(0);
    extracted.update(1);
    check(extracted.phase() == .25 && extracted.events().empty(), "paused event repeated");
}
} // namespace

int main() {
#ifndef SW_NO_HUMANOID
    humanoid();
#endif
    morph();
    assembly();
    quadruped();
    traversal();
}
