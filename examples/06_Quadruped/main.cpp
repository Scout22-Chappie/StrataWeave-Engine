#include <engine/animation/player.hpp>
#include <iostream>
#include <utility>

using namespace omg::animation;

int main() {
    const SkeletonDefinition animal({{"trunk", -1, {{0, .8f, 0}}, {}},
                                     {"front-L", 0, {{.3f, 0, .6f}}, {}}, {"front-R", 0, {{-.3f, 0, .6f}}, {}},
                                     {"rear-L", 0, {{.3f, 0, -.6f}}, {}}, {"rear-R", 0, {{-.3f, 0, -.6f}}, {}}});
    Clip clips[]{{"graze", 1, {}, {}}, {"trot", 1, {}, {{.25f, "diagonal-A"}, {.75f, "diagonal-B"}}}};
    for (unsigned leg = 1; leg <= 4; ++leg) {
        const float swing = leg == 1 || leg == 4 ? .5f : -.5f;
        const glm::vec4 forward{swing, 0, 0, .8660254f}, back{-swing, 0, 0, .8660254f};
        clips[1].channels.push_back({leg, Path::rotation, Interpolation::linear, {0, .5f, 1},
                                     {forward, back, forward}, 0, {}});
    }
    AnimationStateMachine machine;
    machine.states = {{"feed", {{0}}}, {"follow-herd", {{1}}}};
    machine.transitions = {{"feed", "follow-herd", .125f}, {"follow-herd", "feed", .25f}};
    AnimationPlayer player(animal, clips, std::move(machine));
    player.transition("follow-herd");
    player.update(.25f);
    if (player.events().size() != 1 || player.events()[0] != "diagonal-A") return 1;
    const auto &legs = player.update(.25f).local;
    std::cout << player.state() << ": foreleg X rotations " << legs[1].rotation.x << ", " << legs[2].rotation.x << '\n';
    return legs[1].rotation.x < 0 && legs[2].rotation.x > 0 && legs[3].rotation.x > 0 && legs[4].rotation.x < 0 ? 0 : 2;
}
