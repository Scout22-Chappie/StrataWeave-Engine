#include "engine/physics/rigid_world.hpp"
#include "engine/physics/continuous.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace omg::physics::rigid {
namespace {
using V = glm::vec3;
using M = glm::mat3;
using D = glm::dvec3;

bool accepts(const QueryFilter &f, const PartView &p) {
    return p.state.handle != f.ignore && (f.mask & p.filter.group) && (f.group & p.filter.mask) &&
           (f.includeTriggers || p.filter.layer != Layer::trigger);
}
D directionOf(D direction, double distance) {
    const double length = glm::length(direction);
    if (!(length > 0 && std::isfinite(length) && distance >= 0 && std::isfinite(distance)))
        throw std::invalid_argument("invalid query direction or distance");
    return direction / length;
}
M orientation(const Shape &shape, Pose pose) {
    massProperties(shape);
    if (!(std::abs(glm::length(pose.rotation) - 1.f) < 1.e-5f))
        throw std::invalid_argument("invalid query rotation");
    return glm::mat3_cast(pose.rotation);
}

// Clip against the exact primitive in part coordinates. Keep the origin
// relative to the body in double precision, including at planetary scales.
struct Ray {
    D p, d;
    double lo = 0, hi;
    D normal;
    bool clip(D n, double offset) {
        const double gap = offset - glm::dot(n, p), speed = glm::dot(n, d);
        if (speed == 0)
            return gap >= 0;
        const double t = gap / speed;
        if (speed > 0)
            hi = std::min(hi, t);
        else if (t > lo) {
            lo = t;
            normal = n;
        }
        return lo <= hi;
    }
    bool operator()(const Box &box) {
        for (int axis = 0; axis < 3; ++axis) {
            D n(0);
            n[axis] = 1;
            if (!clip(n, box.half[axis]) || !clip(-n, box.half[axis]))
                return false;
        }
        return true;
    }
    bool operator()(const ConvexHull &hull) {
        for (std::size_t i = 0; i < hull.faces().size(); ++i) {
            const D n(hull.normals()[i]), vertex(hull.vertices()[hull.faces()[i].front()]);
            if (!clip(n, glm::dot(n, vertex)))
                return false;
        }
        return true;
    }
    bool operator()(const Ball &ball) { return rounded(ball.radius, 0); }
    bool operator()(const Capsule &capsule) { return rounded(capsule.radius, capsule.halfLength); }
    bool rounded(double radius, double half) {
        const auto radial = p - D(0, 0, std::clamp(p.z, -half, half));
        if (glm::dot(radial, radial) <= radius * radius)
            return true;
        bool hit = false;
        auto test = [&](D origin, D dir, bool cylinder) {
            const double a = glm::dot(dir, dir), b = glm::dot(origin, dir);
            if (a == 0 || b >= 0)
                return;
            const D closest = origin - dir * (b / a);
            const double discriminant = radius * radius - glm::dot(closest, closest);
            if (discriminant < 0)
                return;
            const double t = -b / a - std::sqrt(discriminant / a);
            if (t < 0 || t > hi || (cylinder && std::abs(p.z + d.z * t) > half))
                return;
            normal = glm::normalize(origin + dir * t);
            lo = hi = t;
            hit = true;
        };
        test(p - D(0, 0, half), d, false);
        if (half > 0) {
            test(p + D(0, 0, half), d, false);
            test({p.x, p.y, 0}, {d.x, d.y, 0}, true);
        }
        return hit;
    }
};

struct Cast {
    QueryFilter filter;
    D origin, direction;
    double distance;
    std::optional<QueryHit> hit{};
    void record(const PartView &part, double t, D point, D normal) {
        // visitParts visits IDs and compound children in ascending order.
        if (!hit || t < hit->distance)
            hit = QueryHit{part.state.id, part.state.handle, part.part, t, point, normal};
    }
    static void ray(void *context, const PartView &p) {
        auto &q = *static_cast<Cast *>(context);
        if (!accepts(q.filter, p))
            return;
        const auto &pose = p.state.current;
        const auto body = glm::mat3_cast(glm::normalize(glm::dquat(pose.rotation)));
        const auto axes = body * glm::dmat3(p.axes);
        const auto local = glm::transpose(axes);
        const D start = local * ((q.origin - pose.center) - body * D(p.offset));
        const D direction = local * q.direction;
        Ray r{start, direction, 0, q.hit ? q.hit->distance : q.distance, -direction};
        if (std::visit(r, p.shape))
            q.record(p, r.lo, q.origin + q.direction * r.lo, glm::normalize(axes * r.normal));
    }
};
MovingShape target(const PartView &part, D origin) {
    const auto &pose = part.state.current;
    const M r = glm::mat3_cast(pose.rotation);
    return {part.shape, V(pose.center - origin) + r * part.offset, r * part.axes, {}, {}};
}
struct ShapeQuery {
    Cast cast;
    MovingShape mover;
    std::span<BodyHandle> output{};
    BodyHandle last{};
    std::size_t total{};
    static void visit(void *context, const PartView &p) {
        auto &q = *static_cast<ShapeQuery *>(context);
        auto &c = q.cast;
        if (p.state.handle == q.last || !accepts(c.filter, p))
            return;
        const auto b = target(p, c.origin);
        const auto &a = q.mover;
        const auto gap = continuous_detail::separation(a, b);
        if (gap.distance <= 0) {
            q.last = p.state.handle;
            if (c.direction == D(0)) {
                if (q.total < q.output.size())
                    q.output[q.total] = p.state.handle;
                ++q.total;
            } else if (gap.axis == V(0)) {
                // Coincident rounded cores: use a deterministic surface
                // point rather than asking the solver for a unique normal.
                if (const auto *cap = std::get_if<Capsule>(&p.shape)) {
                    const D n = glm::normalize(D(b.rotation[0]));
                    c.record(p, 0, c.origin + D(b.center) + n * double(cap->radius), n);
                } else {
                    const auto radius = std::get<Ball>(p.shape).radius;
                    c.record(p, 0, c.origin + D(b.center) - c.direction * double(radius), -c.direction);
                }
            } else if (const auto patch = collide(a.shape, {}, a.rotation, b.shape, b.center, b.rotation, 0)) {
                c.record(p, 0, c.origin + D(patch->points[0].b), -D(patch->normal));
            }
            return;
        }
        if (c.distance == 0 || (c.hit && c.hit->distance == 0))
            return;
        const auto result = sweepLinear(a, b, 1.f);
        if (std::holds_alternative<SweepExhausted>(result))
            throw std::runtime_error("shape cast did not converge");
        if (const auto *hit = std::get_if<Impact>(&result))
            c.record(p, c.distance * hit->time, c.origin + D(hit->b), -D(hit->normal));
    }
    void run(const World &world) {
        const auto box = bounds(mover.shape, mover.rotation);
        const D end = cast.origin + cast.direction * cast.distance;
        world.visitParts(glm::min(cast.origin, end) + D(box.lo), glm::max(cast.origin, end) + D(box.hi),
                         this, visit);
    }
};
} // namespace

std::optional<QueryHit> World::raycast(D origin, D direction, double length, QueryFilter filter) const {
    Cast query{filter, origin, directionOf(direction, length), length};
    const D end = origin + query.direction * length;
    visitParts(glm::min(origin, end), glm::max(origin, end), &query, Cast::ray);
    return query.hit;
}
std::optional<QueryHit> World::sphereCast(D origin, double radius, D direction, double length,
                                          QueryFilter filter) const {
    if (!(radius > 0 && radius <= std::numeric_limits<float>::max()))
        throw std::invalid_argument("invalid sphere cast radius");
    return shapeCast(Ball{float(radius)}, {origin}, direction, length, filter);
}
std::optional<QueryHit> World::shapeCast(const Shape &shape, Pose pose, D direction, double length,
                                         QueryFilter filter) const {
    direction = directionOf(direction, length);
    if (length > std::numeric_limits<float>::max())
        throw std::out_of_range("shape cast exceeds local range");
    ShapeQuery query{{filter, pose.center, direction, length},
                     {shape, {}, orientation(shape, pose), V(direction * length), {}}};
    query.run(*this);
    return query.cast.hit;
}
std::size_t World::overlap(const Shape &shape, Pose pose, std::span<BodyHandle> output,
                           QueryFilter filter) const {
    ShapeQuery query{{filter, pose.center, {}, 0}, {shape, {}, orientation(shape, pose), {}, {}}, output};
    query.run(*this);
    return query.total;
}
} // namespace omg::physics::rigid
