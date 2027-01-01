#pragma once

#include <glm/gtc/quaternion.hpp>
#include <span>
#include <string>
#include <vector>

namespace omg::animation {
struct Transform {
    glm::vec3 translation{};
    glm::quat rotation{1,0,0,0};
    glm::vec3 scale{1};
    bool operator==(const Transform&) const = default;
};
struct Node {
    std::string name;
    int parent{-1};
    Transform rest;
    std::vector<float> weights; // Resolved node overrides or mesh defaults.
};
enum class Path { translation, rotation, scale, weights };
enum class Interpolation { step, linear, cubicSpline };
struct Channel {
    unsigned node{};
    Path path{};
    Interpolation interpolation{Interpolation::linear};
    std::vector<float> times;
    // File order XYZW. Cubic splines store incoming tangent, value, outgoing tangent.
    std::vector<glm::vec4> values;
    unsigned weightCount{};
    // Key-major; cubic keys have three consecutive blocks of weightCount floats.
    std::vector<float> weights;
};
struct AnimationEvent {
    float seconds{};
    std::string name;
};
struct Clip {
    std::string name;
    float duration{};
    std::vector<Channel> channels;
    std::vector<AnimationEvent> events;
};
struct Library {
    std::vector<Node> nodes;
    std::vector<unsigned> order; // node indices, parents before children
    std::vector<unsigned> joints;
    std::vector<glm::mat4> inverseBindMatrices;
    std::vector<Clip> clips;
};

// Sample into caller-initialized local data, holding channel endpoints.
// The three-argument overload samples TRS only. For morph targets supply
// pre-sized node-indexed weights, or evaluate a single weights channel.
void sample(const Clip&, float seconds, std::span<Transform> pose);
void sample(const Clip&, float seconds, std::span<Transform> pose,
            std::span<std::vector<float>> weights);
void sampleWeights(const Channel&, float seconds, std::span<float> output);

namespace detail {
std::vector<unsigned> hierarchy(std::span<const Node>);
void validateClip(const Clip&, std::span<const Node>);
// Player and MotionBank establish the target range and key layout at bind time.
void sampleBound(const Clip&, float seconds, std::span<Transform> pose,
                 std::span<std::vector<float>> weights = {});
Transform sampleNode(const Clip&, unsigned node, float seconds, Transform rest);
}
} // namespace omg::animation
