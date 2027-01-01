#include "engine/animation/player.hpp"
#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <limits>
#include <stdexcept>
#include <utility>

namespace omg::animation {
SkeletonDefinition::SkeletonDefinition(std::vector<Node> nodes)
    : nodes_(std::move(nodes)), order_(detail::hierarchy(nodes_)) {}
void SkeletonDefinition::reset(Pose &pose) const {
    pose.local.resize(nodes_.size());
    pose.weights.resize(nodes_.size());
    for (auto i : order_) {
        pose.local[i] = nodes_[i].rest;
        pose.weights[i] = nodes_[i].weights;
    }
}
void SkeletonDefinition::worldMatrices(std::span<const Transform> local, std::span<glm::mat4> world) const {
    if (local.size() != nodes_.size() || world.size() != nodes_.size())
        throw std::invalid_argument("wrong world matrix or pose size");
    for (auto i : order_) {
        const auto &v = local[i];
        auto matrix = glm::scale(glm::mat4_cast(v.rotation), v.scale);
        matrix[3] = glm::vec4(v.translation, 1);
        const int parent = nodes_[i].parent;
        world[i] = parent < 0 ? matrix : world[parent] * matrix;
    }
}
RetargetProfile::RetargetProfile(const SkeletonDefinition &source, const SkeletonDefinition &target,
                                 std::vector<BoneMapping> mappings)
    : source_(&source), target_(&target), mapping_(std::move(mappings)) {
    std::vector<bool> assigned(target.nodes().size());
    for (const auto &m : mapping_) {
        if (m.source >= source.nodes().size() || m.target >= target.nodes().size() || assigned[m.target] ||
            !(std::abs(glm::length(m.axes) - 1.f) < .0001f) || !std::isfinite(m.translationScale) ||
            glm::any(glm::equal(source.nodes()[m.source].rest.scale, glm::vec3(0))))
            throw std::invalid_argument("invalid retarget mapping");
        assigned[m.target] = true;
    }
}
void RetargetProfile::apply(std::span<const Transform> source, std::span<Transform> target) const {
    if (source.size() != source_->nodes().size() || target.size() != target_->nodes().size() ||
        (!source.empty() && source.data() == target.data()))
        throw std::invalid_argument("retarget requires distinct, full pose buffers");
    for (auto i : target_->order()) target[i] = target_->nodes()[i].rest;
    for (const auto &m : mapping_) {
        const auto &rest = source_->nodes()[m.source].rest;
        const auto &v = source[m.source];
        auto &out = target[m.target];
        out.translation += m.axes * (v.translation - rest.translation) * m.translationScale;
        out.rotation = glm::normalize(out.rotation * m.axes * glm::conjugate(rest.rotation) * v.rotation *
                                      glm::conjugate(m.axes));
        out.scale *= v.scale / rest.scale;
    }
}
BoneMask BoneMask::subtree(const SkeletonDefinition &rig, unsigned root) {
    if (root >= rig.nodes().size()) throw std::invalid_argument("invalid subtree root");
    BoneMask result;
    result.weights.resize(rig.nodes().size());
    for (auto i : rig.order()) {
        const auto parent = rig.nodes()[i].parent;
        if (i == root || (parent >= 0 && result.weights[parent] != 0)) result.weights[i] = 1;
    }
    return result;
}

namespace {
bool nonnegative(float x) { return x >= 0 && std::isfinite(x); }
bool influence(float x) { return x >= 0 && x <= 1; }
std::size_t indexOf(const AnimationStateMachine &machine, std::string_view name) {
    const auto &states = machine.states;
    const auto found = std::ranges::find(states, name, &AnimationState::name);
    if (found == states.end()) throw std::invalid_argument("unknown animation state");
    return std::size_t(found - states.begin());
}
struct Mix {
    unsigned a, b;
    float t;
};
Mix select(const BlendTree &tree, float parameter) {
    auto b = std::ranges::upper_bound(tree, parameter, {}, &BlendLeaf::threshold);
    if (b == tree.begin()) return {b->clip, b->clip, 0};
    const auto &a = *(b - 1);
    if (b == tree.end() || parameter == a.threshold || b->clip == a.clip) return {a.clip, a.clip, 0};
    return {a.clip, b->clip, float((double(parameter) - a.threshold) / (double(b->threshold) - a.threshold))};
}
Transform mixTransform(const Transform &a, const Transform &b, float t) {
    return {glm::mix(a.translation, b.translation, t), glm::normalize(glm::slerp(a.rotation, b.rotation, t)),
            glm::mix(a.scale, b.scale, t)};
}
void mixWeights(std::span<float> a, std::span<const float> b, float t) {
    for (std::size_t i = 0; i < a.size(); ++i) a[i] = std::lerp(a[i], b[i], t);
}
void mixPose(Pose &a, const Pose &b, float t) {
    for (std::size_t i = 0; i < a.local.size(); ++i) {
        a.local[i] = mixTransform(a.local[i], b.local[i], t);
        mixWeights(a.weights[i], b.weights[i], t);
    }
}
void overlay(Pose &pose, const Pose &sampled, const Clip &clip, const AnimationLayer &layer) {
    // Only authored properties contribute: an arm rotation never resets its translation.
    const auto &mask = layer.mask.weights;
    for (const auto &c : clip.channels) {
        const auto i = c.node;
        const float t = layer.weight * (mask.empty() ? 1.f : mask[i]);
        if (t == 0) continue;
        auto &a = pose.local[i];
        const auto &b = sampled.local[i];
        switch (c.path) {
        case Path::translation: a.translation = glm::mix(a.translation, b.translation, t); break;
        case Path::rotation: a.rotation = glm::normalize(glm::slerp(a.rotation, b.rotation, t)); break;
        case Path::scale: a.scale = glm::mix(a.scale, b.scale, t); break;
        case Path::weights: mixWeights(pose.weights[i], sampled.weights[i], t); break;
        }
    }
}
struct Step {
    double from, to;
    unsigned loops;
};
Step advance(double &phase, double seconds, float duration, bool loop) {
    const double old = phase;
    const double end = duration > 0 ? old + seconds / duration : old;
    if (!loop) phase = std::min(end, 1.);
    else {
        if (end > std::numeric_limits<unsigned>::max()) throw std::overflow_error("animation cycle overflow");
        phase = end - std::floor(end);
    }
    return {old, phase, loop ? unsigned(end) : 0u};
}
void emit(std::vector<std::string_view> &events, const Clip &clip, Step step) {
    if (clip.events.empty() || (!step.loops && step.from == step.to)) return;
    // Open on the left, closed on the right. Time zero fires once per wrap.
    const double first = step.from * clip.duration, last = step.to * clip.duration;
    for (const auto &e : clip.events)
        if (e.seconds > first && (step.loops || e.seconds <= last)) events.push_back(e.name);
    if (!step.loops) return;
    for (unsigned i = 1; i < step.loops; ++i)
        for (const auto &e : clip.events) events.push_back(e.name);
    for (const auto &e : clip.events)
        if (e.seconds <= last) events.push_back(e.name);
}
RootMotion relative(const Transform &a, const Transform &b) {
    const auto inverse = glm::conjugate(a.rotation);
    return {inverse * (b.translation - a.translation), glm::normalize(inverse * b.rotation)};
}
RootMotion compose(const RootMotion &a, const RootMotion &b) {
    return {a.translation + a.rotation * b.translation, glm::normalize(a.rotation * b.rotation)};
}
// The authored end and start need not coincide. Compose rigid deltas instead of
// subtracting the wrapped poses; the second stride turns with the first one.
RootMotion extract(Step step, const Transform &current, const auto &rootAt) {
    const auto previous = rootAt(step.from);
    if (!step.loops) return relative(previous, current);
    const auto start = rootAt(0), end = rootAt(1);
    auto motion = relative(previous, end);
    auto cycle = relative(start, end);
    for (auto n = step.loops - 1; n; n >>= 1) {
        if (n & 1) motion = compose(motion, cycle);
        if (n > 1) cycle = compose(cycle, cycle);
    }
    return compose(motion, relative(start, current));
}
} // namespace

AnimationPlayer::AnimationPlayer(const SkeletonDefinition &skeleton, std::span<const Clip> clips,
                                 AnimationStateMachine machine)
    : skeleton_(&skeleton), clips_(clips), machine_(std::move(machine)), layerPhase_(machine_.layers.size()) {
    const auto nodes = skeleton.nodes();
    if (machine_.states.empty() || (machine_.rootMotion != RootMotionPolicy::preserve && machine_.root >= nodes.size()))
        throw std::invalid_argument("missing initial state or invalid root node");
    for (const auto &clip : clips_) detail::validateClip(clip, nodes);
    bool scratch = !machine_.layers.empty();
    for (std::size_t i = 0; i < machine_.states.size(); ++i) {
        const auto &s = machine_.states[i];
        if (s.name.empty() || s.motion.empty() || !nonnegative(s.speed) || indexOf(machine_, s.name) != i)
            throw std::invalid_argument("invalid or duplicate animation state");
        float previous = -std::numeric_limits<float>::infinity();
        for (auto leaf : s.motion) {
            if (leaf.clip >= clips_.size() || !std::isfinite(leaf.threshold) || leaf.threshold <= previous)
                throw std::invalid_argument("invalid animation blend tree");
            previous = leaf.threshold;
        }
        scratch |= s.motion.size() > 1;
    }
    for (const auto &edge : machine_.transitions) {
        indexOf(machine_, edge.from);
        indexOf(machine_, edge.to);
        if (!nonnegative(edge.seconds)) throw std::invalid_argument("invalid transition time");
    }
    for (const auto &layer : machine_.layers) {
        const auto &mask = layer.mask.weights;
        if (layer.clip >= clips_.size() || !influence(layer.weight) || !nonnegative(layer.speed) ||
            (!mask.empty() && mask.size() != nodes.size()) || !std::ranges::all_of(mask, influence))
            throw std::invalid_argument("invalid animation layer");
    }
    if (scratch) skeleton.reset(scratch_);
    update(0);
}
void AnimationPlayer::transition(std::string_view destination) {
    for (const auto &edge : machine_.transitions) {
        if (edge.from != state() || edge.to != destination) continue;
        if (edge.seconds > 0) previous_ = base_;
        state_ = indexOf(machine_, destination);
        phase_ = elapsed_ = 0;
        fade_ = edge.seconds;
        update(0);
        return;
    }
    throw std::invalid_argument("animation transition not configured");
}
void AnimationPlayer::setSpeed(float multiplier) {
    if (!nonnegative(multiplier)) throw std::invalid_argument("invalid animation speed");
    speed_ = multiplier;
}
void AnimationPlayer::setLayerWeight(unsigned layer, float weight) {
    if (!influence(weight)) throw std::invalid_argument("invalid layer weight");
    machine_.layers.at(layer).weight = weight;
}
const Pose &AnimationPlayer::update(float seconds, float blendParameter) {
    if (!nonnegative(seconds) || !std::isfinite(blendParameter)) throw std::invalid_argument("invalid animation step");
    const auto &s = machine_.states[state_];
    const auto [a, b, t] = select(s.motion, blendParameter);
    const auto &first = clips_[a], &second = clips_[b];
    const double dt = double(seconds) * speed_;
    const auto step = advance(phase_, dt * s.speed, std::lerp(first.duration, second.duration, t), s.loop);
    events_.clear();
    emit(events_, t < .5f ? first : second, step);
    const auto evaluate = [&](const Clip &clip, Pose &pose) {
        skeleton_->reset(pose);
        detail::sampleBound(clip, float(phase_ * clip.duration), pose.local, pose.weights);
    };
    evaluate(first, base_);
    if (t > 0) {
        evaluate(second, scratch_);
        mixPose(base_, scratch_, t);
    }
    motion_ = {};
    const auto root = machine_.root;
    if (machine_.rootMotion == RootMotionPolicy::extract && (step.from != step.to || step.loops)) {
        const auto &rest = skeleton_->nodes()[root].rest;
        motion_ = extract(step, base_.local[root], [&](double phase) {
            auto at = [&](const Clip &clip) { return detail::sampleNode(clip, root, float(phase * clip.duration), rest); };
            return t > 0 ? mixTransform(at(first), at(second), t) : at(first);
        });
    }
    if (elapsed_ < fade_) {
        elapsed_ += float(dt);
        if (elapsed_ < fade_) mixPose(base_, previous_, 1.f - elapsed_ / fade_);
    }
    if (!machine_.layers.empty()) layered_ = base_;
    for (std::size_t i = 0; i < machine_.layers.size(); ++i) {
        const auto &layer = machine_.layers[i];
        const auto &clip = clips_[layer.clip];
        const auto layerStep = advance(layerPhase_[i], dt * layer.speed, clip.duration, layer.loop);
        if (layer.weight == 0) continue;
        emit(events_, clip, layerStep);
        detail::sampleBound(clip, float(layerStep.to * clip.duration), scratch_.local, scratch_.weights);
        overlay(layered_, scratch_, clip, layer);
    }
    if (machine_.rootMotion != RootMotionPolicy::preserve) {
        auto &out = machine_.layers.empty() ? base_ : layered_;
        const auto &rest = skeleton_->nodes()[root].rest;
        out.local[root].translation = rest.translation;
        out.local[root].rotation = rest.rotation;
    }
    return pose();
}
} // namespace omg::animation
