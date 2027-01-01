#include <engine/animation/player.hpp>
#include <cmath>
#include <iostream>
#include <utility>

using namespace omg::animation;

int main() {
    // The face has two morph targets: smile and blink. Keep its default blink.
    const SkeletonDefinition character({{"pelvis", -1, {{0, 1, 0}}, {}},
                                        {"arm", 0, {{.25f, .5f, 0}}, {}},
                                        {"hand", 1, {{.5f, 0, 0}}, {}},
                                        {"face", 0, {{0, .8f, 0}}, {0, .1f}}});
    const Clip clips[]{
        {"rest", 1, {}, {}},
        {"wave", 1, {{1, Path::rotation, Interpolation::linear, {0, .5f, 1},
                      {{0, 0, 0, 1}, {0, 0, .70710678f, .70710678f}, {0, 0, 0, 1}}, 0, {}}}, {}},
        {"smile", 1, {{3, Path::weights, Interpolation::linear, {0, 1}, {}, 2, {0, .1f, 1, .1f}}}, {}}};
    AnimationStateMachine machine;
    machine.states = {{"greet", {{0, 0}, {1, 1}}}};
    machine.layers = {{2, 1, BoneMask::subtree(character, 3)}};
    AnimationPlayer player(character, clips, std::move(machine));
    const Pose &pose = player.update(.5f, .5f);
    glm::mat4 world[4];
    character.worldMatrices(pose.local, world);
    const auto hand = world[2][3];
    std::cout << "hand: " << hand.x << ", " << hand.y << "; smile: " << pose.weights[3][0] << '\n';
    return std::abs(hand.x - .6035534f) < .0001f && std::abs(hand.y - 1.8535534f) < .0001f &&
           pose.weights[3][0] == .5f && pose.weights[3][1] == .1f ? 0 : 1;
}
