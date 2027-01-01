#include "engine/physics/rigid_internal.hpp"
#include <stdexcept>

namespace omg::physics::rigid {
struct Checkpoint::Data {
    struct Member {
        runtime::Island island;
        Filter filter;
        bool shapeChanged;
    };
    std::uint64_t owner, topology, revision, scene;
    std::vector<State> states;
    std::vector<Member> members;
    std::vector<Contact> contacts;
    std::vector<Event> triggers;
    std::vector<CollisionReport> impacts;
    std::optional<std::uint64_t> staticEpoch;
    std::optional<Gravity> priorGravity;
    std::optional<glm::dvec3> anchor;
    LocalFrame frame;
    Schedule timing;
    solver::Softness soft;
    float h, lastH;
    bool tracking;
};
Snapshot Checkpoint::snapshot() const & { return {data_->states}; }
std::uint64_t Checkpoint::revision() const { return data_->revision; }

Checkpoint World::save() const {
    const auto &x = *impl_;
    auto data = std::make_shared<Checkpoint::Data>();
    data->owner = x.identity;
    data->topology = x.topology;
    data->revision = x.revision;
    data->states.assign(x.states.begin(), x.states.end());
    data->members.reserve(x.states.size());
    for (const auto &s : x.states) {
        const auto i = s.handle.slot;
        const auto &p = x.properties[i];
        data->members.push_back({x.islands[i], p.filter, p.shapeChanged});
    }
    data->contacts.assign(contacts().begin(), contacts().end());
    data->triggers.assign(triggers().begin(), triggers().end());
    data->tracking = x.reports.has_value();
    if (x.reports)
        data->impacts.assign(impacts().begin(), impacts().end());
    data->staticEpoch = x.staticEpoch;
    data->scene = x.scene;
    data->priorGravity = x.priorGravity;
    data->anchor = x.anchor;
    data->frame = x.frame;
    data->timing = x.timing;
    data->soft = x.soft;
    data->h = x.h;
    data->lastH = x.lastH;
    return Checkpoint(std::move(data));
}

void World::restore(const Checkpoint &checkpoint) {
    auto &x = *impl_;
    if (!checkpoint.data_ || checkpoint.data_->owner != x.identity || checkpoint.data_->topology != x.topology)
        throw std::invalid_argument("checkpoint requires the original world and topology");
    const auto &data = *checkpoint.data_;
    if (data.contacts.size() > x.history.size() || data.triggers.size() > x.events.size() ||
        data.tracking != x.reports.has_value())
        throw std::invalid_argument("checkpoint requires compatible budgets and impact tracking");
    if (x.reports) {
        x.reports->prepare(x.pages, data.timing);
        x.reports->published.assign(data.impacts.begin(), data.impacts.end());
    }
    x.revision = data.revision;
    x.staticEpoch = data.staticEpoch;
    x.scene = data.scene;
    x.priorGravity = data.priorGravity;
    x.anchor = data.anchor;
    x.frame = data.frame;
    x.timing = data.timing;
    x.soft = data.soft;
    x.h = data.h;
    x.lastH = data.lastH;
    std::ranges::copy(data.contacts, x.history.begin());
    std::ranges::copy(data.triggers, x.events.begin());
    x.cached = data.contacts.size();
    x.published = data.triggers.size();
    x.tree.clear();
    x.committed.clear();
    x.sleepers = 0;
    x.dirty = true;
    for (std::size_t k = 0; k < data.states.size(); ++k) {
        auto &s = x.states[k];
        s = data.states[k];
        const auto &member = data.members[k];
        const auto i = s.handle.slot;
        auto &p = x.properties[i];
        p.filter = member.filter;
        p.shapeChanged = member.shapeChanged;
        p.indexed = false;
        auto &node = x.islands[i];
        node = member.island;
        if (!x.policy.sleeping) {
            node.sleeping = false;
            node.quiet = 0;
        }
        x.sleepers += node.sleeping;
        if (x.anchor)
            x.indexAtRest(s);
        x.indexPublished(s);
    }
}
} // namespace omg::physics::rigid
