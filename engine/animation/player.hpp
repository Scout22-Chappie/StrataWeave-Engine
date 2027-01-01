#pragma once

#include "engine/animation/clip.hpp"
#include <cstddef>
#include <string_view>

namespace omg::animation {
struct Pose {
    std::vector<Transform> local;
    std::vector<std::vector<float>> weights;
};

// Node indices remain in file order; evaluation order is derived from parents.
class SkeletonDefinition {
  public:
    explicit SkeletonDefinition(std::vector<Node> nodes);
    std::span<const Node> nodes() const { return nodes_; }
    std::span<const unsigned> order() const { return order_; }
    void reset(Pose &) const;
    void worldMatrices(std::span<const Transform> local, std::span<glm::mat4> world) const;

  private:
    std::vector<Node> nodes_;
    std::vector<unsigned> order_;
};

struct BoneMapping {
    unsigned source{}, target{};
    float translationScale{1};
    glm::quat axes{1, 0, 0, 0};
};
// Local bind-relative mapping. Unmapped destination nodes retain their rest pose.
class RetargetProfile {
  public:
    RetargetProfile(const SkeletonDefinition &source, const SkeletonDefinition &target, std::vector<BoneMapping>);
    void apply(std::span<const Transform> source, std::span<Transform> target) const;

  private:
    const SkeletonDefinition *source_, *target_;
    std::vector<BoneMapping> mapping_;
};

struct BoneMask {
    std::vector<float> weights; // Empty: all nodes. Otherwise one influence in [0,1] per node.
    static BoneMask subtree(const SkeletonDefinition &, unsigned root);
};
struct AnimationLayer {
    unsigned clip{};
    float weight{1};
    BoneMask mask;
    float speed{1};
    bool loop{true};
};
struct BlendLeaf {
    unsigned clip{};
    float threshold{};
};
// Piecewise linear 1D tree; neighboring clips share normalized phase.
using BlendTree = std::vector<BlendLeaf>;
struct AnimationState {
    std::string name;
    BlendTree motion;
    float speed{1};
    bool loop{true};
};
struct Transition {
    std::string from, to;
    float seconds{};
};
enum class RootMotionPolicy { preserve, extract, remove };
struct RootMotion {
    glm::vec3 translation{};
    glm::quat rotation{1, 0, 0, 0};
};
struct AnimationStateMachine {
    std::vector<AnimationState> states; // First state is initial.
    std::vector<Transition> transitions;
    std::vector<AnimationLayer> layers; // Applied in order after the state crossfade.
    RootMotionPolicy rootMotion{RootMotionPolicy::preserve};
    unsigned root{};
};

// Skeleton and clip storage must outlive the player and stay immutable. State,
// clocks, sampled data and event views are per player, never shared between actors.
class AnimationPlayer {
  public:
    AnimationPlayer(const SkeletonDefinition &, std::span<const Clip>, AnimationStateMachine);
    void transition(std::string_view destination);
    void setSpeed(float multiplier);
    void setLayerWeight(unsigned layer, float weight);
    const Pose &update(float seconds, float blendParameter = 0);
    const Pose &pose() const { return machine_.layers.empty() ? base_ : layered_; }
    std::string_view state() const { return machine_.states[state_].name; }
    double phase() const { return phase_; }
    RootMotion rootMotion() const { return motion_; } // Last step, in the previous root's frame.
    std::span<const std::string_view> events() const { return events_; }

  private:
    const SkeletonDefinition *skeleton_;
    std::span<const Clip> clips_;
    AnimationStateMachine machine_;
    std::size_t state_{};
    double phase_{};
    float speed_{1}, fade_{}, elapsed_{};
    std::vector<double> layerPhase_;
    Pose base_, previous_, scratch_, layered_;
    RootMotion motion_;
    std::vector<std::string_view> events_;
};
} // namespace omg::animation
