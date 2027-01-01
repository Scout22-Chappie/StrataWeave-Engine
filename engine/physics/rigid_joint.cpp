#include "engine/physics/rigid_internal.hpp"
#include <cmath>
#include <stdexcept>

namespace omg::physics::rigid {
void World::createJoint(Joint joint) {
    auto &x = *impl_;
    const auto a = joint.a.slot, b = joint.b.slot;
    if (!joint.id || !alive(joint.a) || !alive(joint.b) || a == b ||
        (!x.properties[a].mass && !x.properties[b].mass) || !std::isfinite(glm::length(joint.anchorA)) ||
        !std::isfinite(glm::length(joint.anchorB)) || !(joint.length >= 0 && std::isfinite(joint.length)) ||
        !(joint.bias >= 0 && joint.bias <= 1))
        throw std::invalid_argument("invalid joint");
    const auto pos = std::ranges::lower_bound(x.joints, joint.id, {}, &Joint::id);
    if (pos != x.joints.end() && pos->id == joint.id)
        throw std::invalid_argument("duplicate joint ID");
    x.joints.insert(pos, joint);
    x.wakeSupport(a);
    x.wakeSupport(b);
    ++x.topology;
}
void World::destroyJoint(std::uint64_t id) {
    auto &x = *impl_;
    const auto pos = std::ranges::lower_bound(x.joints, id, {}, &Joint::id);
    if (pos == x.joints.end() || pos->id != id)
        throw std::invalid_argument("unknown joint ID");
    x.joints.erase(pos);
    ++x.topology;
}
std::span<const Joint> World::joints() const { return impl_->joints; }

void World::Impl::solveJoints() {
    for (const auto &joint : joints) {
        const auto a = joint.a.slot, b = joint.b.slot;
        const V ra = axes[a] * joint.anchorA, rb = axes[b] * joint.anchorB;
        const V delta = (base[b] - base[a]) + (dx[b] - dx[a]) + (rb - ra);
        const float ma = properties[a].mass, mb = properties[b].mass;
        const auto constrain = [&](V axis, float error) {
            const V ja = glm::cross(ra, axis), jb = glm::cross(rb, axis);
            const V ia = inverse[a] * ja, ib = inverse[b] * jb;
            const float mobility = ma + mb + glm::dot(ja, ia) + glm::dot(jb, ib);
            const float speed = glm::dot(velocity[b] - velocity[a], axis) + glm::dot(jb, spin[b]) -
                                glm::dot(ja, spin[a]);
            const float impulse = (speed + joint.bias * error / h) / mobility;
            velocity[a] += axis * (impulse * ma);
            spin[a] += ia * impulse;
            velocity[b] -= axis * (impulse * mb);
            spin[b] -= ib * impulse;
        };
        if (joint.length > 0) {
            const float distance = glm::length(delta);
            constrain(distance > 0 ? delta / distance : axes[a][0], distance - joint.length);
        } else {
            for (int k = 0; k < 3; ++k)
                constrain(M(1)[k], delta[k]);
        }
    }
}
} // namespace omg::physics::rigid
