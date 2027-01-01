#include "engine/animation/clip.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace omg::animation {
namespace {
template<class V> bool finite(const V &v) {
    for (int i = 0; i < v.length(); ++i)
        if (!std::isfinite(v[i])) return false;
    return true;
}
bool finiteWeights(std::span<const float> weights) {
    return std::ranges::all_of(weights, [](float x) { return std::isfinite(x); });
}
void validate(const Channel &c) {
    if (c.path > Path::weights || c.path < Path::translation ||
        c.interpolation < Interpolation::step || c.interpolation > Interpolation::cubicSpline || c.times.empty())
        throw std::invalid_argument("invalid animation channel");
    float previous = -1;
    for (float t : c.times) {
        if (!(std::isfinite(t) && t >= 0 && t > previous))
            throw std::invalid_argument("invalid animation key times");
        previous = t;
    }
    const bool cubic = c.interpolation == Interpolation::cubicSpline;
    const auto count = c.times.size() * (cubic ? 3 : 1);
    if (c.path == Path::weights) {
        if (!c.weightCount || c.weights.size() % c.weightCount || c.weights.size() / c.weightCount != count ||
            !finiteWeights(c.weights))
            throw std::invalid_argument("invalid morph keys");
    } else {
        if (c.values.size() != count || !std::ranges::all_of(c.values, finite<glm::vec4>))
            throw std::invalid_argument("invalid transform keys");
        if (c.path == Path::rotation)
            for (std::size_t i = cubic ? 1 : 0; i < count; i += cubic ? 3 : 1)
                if (std::abs(glm::length(c.values[i]) - 1.f) > .0001f)
                    throw std::invalid_argument("non-unit rotation key");
    }
}

struct Segment {
    std::size_t key;
    float t{}, dt{};
};
Segment locate(const Channel &c, float seconds) {
    const auto &keys = c.times;
    if (seconds <= keys.front()) return {0};
    if (seconds >= keys.back()) return {keys.size() - 1};
    const auto i = std::size_t(std::upper_bound(keys.begin(), keys.end(), seconds) - keys.begin() - 1);
    if (c.interpolation == Interpolation::step) return {i};
    const float dt = keys[i + 1] - keys[i];
    return {i, (seconds - keys[i]) / dt, dt};
}
// glTF Appendix C.5: scale tangents (derivatives per second) by segment duration.
template<class T> T hermite(const T *value, std::size_t stride, Segment s) {
    const float t = s.t, t2 = t * t, t3 = t2 * t;
    return (2*t3 - 3*t2 + 1)*value[0] + (s.dt*(t3 - 2*t2 + t))*value[stride]
         + (3*t2 - 2*t3)*value[3*stride] + (s.dt*(t3 - t2))*value[2*stride];
}
void morph(const Channel &c, float seconds, std::span<float> output) {
    const Segment s = locate(c, seconds);
    const bool cubic = c.interpolation == Interpolation::cubicSpline;
    const auto n = output.size();
    const auto *v = c.weights.data() + n * (cubic ? 3*s.key + 1 : s.key);
    if (!s.dt) std::copy_n(v, n, output.begin());
    else for (std::size_t i = 0; i < n; ++i)
        output[i] = cubic ? hermite(v + i, n, s) : std::lerp(v[i], v[n + i], s.t);
}
glm::quat quaternion(glm::vec4 v) { return {v.w, v.x, v.y, v.z}; }
void transform(const Channel &c, float seconds, Transform &local) {
    const Segment s = locate(c, seconds);
    const bool cubic = c.interpolation == Interpolation::cubicSpline;
    const auto *v = c.values.data() + (cubic ? 3*s.key + 1 : s.key);
    if (s.dt && !cubic && c.path == Path::rotation) {
        local.rotation = glm::slerp(quaternion(v[0]), quaternion(v[1]), s.t);
        return;
    }
    const auto value = !s.dt ? *v : cubic ? hermite(v, 1, s) : glm::mix(v[0], v[1], s.t);
    if (c.path == Path::translation) local.translation = glm::vec3(value);
    else if (c.path == Path::scale) local.scale = glm::vec3(value);
    else {
        // Cubic quaternion interpolation uses signed authored components.
        const float norm = glm::length(value);
        if (!(norm > 0 && std::isfinite(norm))) throw std::domain_error("undefined rotation");
        local.rotation = quaternion(value / norm);
    }
}
void checkTargets(const Clip &clip, std::size_t count, std::span<std::vector<float>> weights, bool trsOnly) {
    for (const auto &c : clip.channels) {
        validate(c);
        if (c.node >= count) throw std::invalid_argument("clip pose buffer too small");
        if (!trsOnly && c.path == Path::weights && (c.node >= weights.size() || weights[c.node].size() != c.weightCount))
            throw std::invalid_argument("wrong morph target count");
    }
}
} // namespace

std::vector<unsigned> detail::hierarchy(std::span<const Node> nodes) {
    if (nodes.size() > std::size_t(std::numeric_limits<int>::max()))
        throw std::length_error("node index exceeds parent range");
    std::vector<unsigned> order;
    order.reserve(nodes.size());
    std::vector<unsigned char> mark(nodes.size());
    // Walk parent links, then reverse just the new chain. No recursion for deep rigs.
    for (unsigned i = 0; i < nodes.size(); ++i) {
        const auto &r = nodes[i].rest;
        if (!finite(r.translation) || !finite(r.scale) || !finite(r.rotation) ||
            std::abs(glm::length(r.rotation) - 1.f) > .0001f || !finiteWeights(nodes[i].weights))
            throw std::invalid_argument("invalid rest pose");
        const auto start = order.size();
        for (int j = int(i); j != -1; j = nodes[j].parent) {
            if (j < 0 || std::size_t(j) >= nodes.size() || mark[j] == 1)
                throw std::invalid_argument("invalid or cyclic node parent");
            if (mark[j] == 2) break;
            mark[j] = 1;
            order.push_back(unsigned(j));
        }
        std::reverse(order.begin() + start, order.end());
        for (auto k = start; k < order.size(); ++k) mark[order[k]] = 2;
    }
    return order;
}
void detail::validateClip(const Clip &clip, std::span<const Node> nodes) {
    if (!(clip.duration >= 0 && std::isfinite(clip.duration))) throw std::invalid_argument("invalid clip duration");
    std::vector<unsigned char> targets(nodes.size());
    for (const auto &c : clip.channels) {
        validate(c);
        const auto bit = 1u << unsigned(c.path);
        if (c.node >= nodes.size() || (targets[c.node] & bit) || c.times.back() > clip.duration ||
            (c.path == Path::weights && c.weightCount != nodes[c.node].weights.size()))
            throw std::invalid_argument("invalid clip target or time range");
        targets[c.node] |= static_cast<unsigned char>(bit);
    }
    float previous = 0;
    for (const auto &event : clip.events) {
        if (event.name.empty() || !(event.seconds >= previous && event.seconds <= clip.duration))
            throw std::invalid_argument("invalid or unsorted animation events");
        previous = event.seconds;
    }
}
Transform detail::sampleNode(const Clip &clip, unsigned node, float seconds, Transform rest) {
    for (const auto &c : clip.channels)
        if (c.node == node && c.path != Path::weights) transform(c, seconds, rest);
    return rest;
}
void detail::sampleBound(const Clip &clip, float seconds, std::span<Transform> pose,
                         std::span<std::vector<float>> weights) {
    if (!std::isfinite(seconds)) throw std::invalid_argument("non-finite clip time");
    for (const auto &c : clip.channels) {
        if (c.path != Path::weights) transform(c, seconds, pose[c.node]);
        else if (!weights.empty()) morph(c, seconds, weights[c.node]);
    }
}
void sample(const Clip &clip, float seconds, std::span<Transform> pose) {
    checkTargets(clip, pose.size(), {}, true);
    detail::sampleBound(clip, seconds, pose);
}
void sample(const Clip &clip, float seconds, std::span<Transform> pose, std::span<std::vector<float>> weights) {
    checkTargets(clip, pose.size(), weights, false);
    detail::sampleBound(clip, seconds, pose, weights);
}
void sampleWeights(const Channel &c, float seconds, std::span<float> output) {
    validate(c);
    if (!std::isfinite(seconds) || c.path != Path::weights || output.size() != c.weightCount)
        throw std::invalid_argument("invalid morph sample");
    morph(c, seconds, output);
}
} // namespace omg::animation
