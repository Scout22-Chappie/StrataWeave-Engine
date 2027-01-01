#pragma once

#include "engine/renderer/optics.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace omg {
// Each bit is one immutable version. New versions may use additional one-bit IDs.
enum class PassId { Triangle, Shadow, Opaque, Tone, Occlusion, Exposure,
                    Down0, Down1, Down2, Down3, Down4, Up3, Up2, Up1, Up0, HiZ0, HiZ1, HiZ2, HiZ3, HiZ4, Ssr, Volume, Resolve };
enum RenderResource : std::uint32_t {
    Color = 1, Depth = 2, ShadowMap = 4, Hdr = 8, SkinSpecular = 16,
    AoMap = 32, Adapted = 64, Bloom0 = 128, Bloom1 = 256, Bloom2 = 512,
    Bloom3 = 1024, Bloom4 = 2048, Scatter3 = 4096, Scatter2 = 8192,
    Scatter1 = 16384, Scatter0 = 32768,
    Z0 = 1u<<16, Z1 = 1u<<17, Z2 = 1u<<18, Z3 = 1u<<19, Z4 = 1u<<20,
    Reflections = 1u<<21, Shafts = 1u<<22, Resolved = 1u<<23,
    History = 1u<<24, TemporalHistory = 1u<<25, SurfaceData = 1u<<26
};
inline constexpr std::array opticalPasses{PassId::Occlusion, PassId::Exposure,
    PassId::Down0, PassId::Down1, PassId::Down2, PassId::Down3, PassId::Down4,
    PassId::Up3, PassId::Up2, PassId::Up1, PassId::Up0,
    PassId::HiZ0, PassId::HiZ1, PassId::HiZ2, PassId::HiZ3, PassId::HiZ4,
    PassId::Ssr, PassId::Volume, PassId::Resolve};
inline constexpr unsigned opticalCount = opticalPasses.size();
inline constexpr std::array opticalNames{"Occlusion", "Exposure", "Down0", "Down1", "Down2",
                                         "Down3", "Down4", "Up3", "Up2", "Up1", "Up0",
                                         "HiZ0", "HiZ1", "HiZ2", "HiZ3", "HiZ4", "Ssr", "Volume", "Resolve"};
constexpr bool stageTwo(PassId pass) { return pass >= PassId::HiZ0 && pass <= PassId::Resolve; }
constexpr bool optical(PassId pass) { return pass >= PassId::Occlusion && pass <= PassId::Resolve; }
constexpr unsigned opticalIndex(PassId pass) { return unsigned(pass) - unsigned(PassId::Occlusion); }
constexpr RenderResource opticalOutput(PassId pass) {
    return static_cast<RenderResource>(AoMap << opticalIndex(pass));
}
constexpr unsigned opticalScale(PassId pass) {
    constexpr unsigned scale[]{2, 0, 2, 4, 8, 16, 32, 16, 8, 4, 2, 2, 4, 8, 16, 32, 2, 2, 1};
    return scale[opticalIndex(pass)];
}
constexpr unsigned opticalExtent(PassId pass, unsigned size) {
    const auto divisor = opticalScale(pass);
    return divisor ? (size + divisor - 1) / divisor : 1;
}
// Linear inputs occupy 10..12 and 14..15. Slot 13 is the opaque surface record.
constexpr std::array<RenderResource, 5> opticalInputs(PassId pass) {
    if (pass == PassId::Tone) return {AoMap, Scatter0, Adapted, Resolved, Hdr};
    if (pass == PassId::Resolve) return {Reflections, Shafts, TemporalHistory, AoMap, SkinSpecular};
    if (pass == PassId::Ssr) return {Z0, Z1, Z2, Z3, Z4};
    if (pass == PassId::HiZ0 || pass == PassId::Volume) return {Hdr, Hdr, Hdr, Hdr, Hdr};
    if (stageTwo(pass)) return {opticalOutput(opticalPasses[opticalIndex(pass)-1]), Hdr, Hdr, Hdr, Hdr};
    if (pass == PassId::Exposure) return {History, Hdr, Hdr, Hdr, Hdr};
    if (pass <= PassId::Down0) return {Hdr, Hdr, Hdr, Hdr, Hdr};
    const auto i = opticalIndex(pass);
    return {opticalOutput(opticalPasses[i - 1]),
            pass >= PassId::Up3 ? opticalOutput(opticalPasses[12 - i]) : Hdr, Hdr, Hdr, Hdr};
}
enum class GraphAccess { Undefined, DepthWrite, ColorWrite, Sampled };
// Each class denotes one exact format, extent, usage and sample count.
enum class GraphImage { Display, WindowDepth, ShadowDepth, WindowHdr, Meter, Surface, Temporal, Half, Quarter, Eighth, Sixteenth, ThirtySecond };
struct ResourceDescription {
    RenderResource resource;
    GraphImage image;
    GraphAccess imported = GraphAccess::Undefined;
};
inline constexpr std::array sceneResources{ResourceDescription{Color, GraphImage::Display},
                                           ResourceDescription{Depth, GraphImage::WindowDepth},
                                           ResourceDescription{ShadowMap, GraphImage::ShadowDepth},
                                           ResourceDescription{Hdr, GraphImage::WindowHdr},
                                           ResourceDescription{SkinSpecular, GraphImage::WindowHdr}};

inline constexpr auto transportResources = [] {
    std::array<ResourceDescription, sceneResources.size()+1> result{};
    std::ranges::copy(sceneResources, result.begin());
    result.back() = {SurfaceData, GraphImage::Surface};
    return result;
}();

struct PassDescription {
    PassId id;
    std::uint32_t reads;
    std::uint32_t writes;
    bool sideEffect = false;
};
struct GraphTransition {
    RenderResource resource;
    GraphAccess before, after;
};
struct ResourceLifetime {
    std::size_t first, last, slot;
};

class RenderGraph {
    std::vector<PassId> order_;
    std::unordered_map<PassId, std::vector<GraphTransition>> transitions_;
    std::unordered_map<RenderResource, ResourceLifetime> lifetimes_;
    std::vector<PassDescription> live_;

    template <class F> static void each(std::uint32_t mask, F visit) {
        while (mask) {
            visit(static_cast<RenderResource>(mask & (0u - mask)));
            mask &= mask - 1;
        }
    }

    // Validate the whole DAG, including unreachable branches, before pruning it.
    void sort(std::span<const PassDescription> passes, std::uint32_t declared, std::uint32_t imports,
              std::uint32_t outputs) {
        using Index = std::size_t;
        std::unordered_map<RenderResource, Index> writer;
        std::vector<std::vector<Index>> readers(passes.size());
        std::vector<Index> pending(passes.size()), ready;
        for (Index i = 0; i < passes.size(); ++i) {
            const auto &p = passes[i];
            if (!transitions_.try_emplace(p.id).second || (!p.writes && !p.sideEffect))
                throw std::invalid_argument("duplicate or empty render pass");
            if (((p.reads | p.writes) & ~declared) || (p.writes & (p.reads | imports)))
                throw std::invalid_argument("undeclared image or conflicting use");
            each(p.writes, [&](auto r) {
                if (!writer.emplace(r, i).second)
                    throw std::invalid_argument("multiple producers for image version");
            });
        }
        each(outputs, [&](auto r) {
            if (!writer.contains(r))
                throw std::invalid_argument("missing graph output");
        });
        for (Index i = 0; i < passes.size(); ++i) {
            each(passes[i].reads & ~imports, [&](auto r) {
                if (!writer.contains(r))
                    throw std::invalid_argument("missing image producer");
                readers[writer.at(r)].push_back(i);
                ++pending[i];
            });
            if (!pending[i])
                ready.push_back(i);
        }
        for (Index i = 0; i < ready.size(); ++i)
            for (auto consumer : readers[ready[i]])
                if (!--pending[consumer])
                    ready.push_back(consumer);
        if (ready.size() != passes.size())
            throw std::invalid_argument("cycle in render graph");
        auto needed = outputs;
        for (auto it = ready.rbegin(); it != ready.rend(); ++it) {
            auto p = passes[*it];
            if (!outputs || p.sideEffect || (p.writes & needed)) {
                live_.push_back(p);
                needed |= p.reads;
            } else {
                transitions_.erase(p.id);
            }
        }
        std::reverse(live_.begin(), live_.end());
    }

    void schedule(const std::unordered_map<RenderResource, ResourceDescription> &resources,
                  std::uint32_t outputs) {
        for (std::size_t i = 0; i < live_.size(); ++i) {
            auto p = live_[i];
            order_.push_back(p.id);
            each(p.reads | p.writes, [&](auto r) {
                lifetimes_.try_emplace(r, ResourceLifetime{i, i, 0}).first->second.last = i;
            });
        }

        struct Slot {
            GraphImage image;
            std::size_t last;
            GraphAccess access;
            bool reusable;
        };
        std::vector<Slot> slots;
        for (std::size_t i = 0; i < live_.size(); ++i) {
            auto p = live_[i];
            each(p.reads | p.writes, [&](auto r) {
                const auto &desc = resources.at(r);
                auto &life = lifetimes_.at(r);
                if (life.first == i) {
                    bool transient = desc.imported == GraphAccess::Undefined &&
                                     desc.image != GraphImage::Display && !(outputs & r);
                    life.slot = slots.size();
                    if (transient) {
                        for (std::size_t j = 0; j < slots.size(); ++j) {
                            const auto &slot = slots[j];
                            if (slot.reusable && slot.last < i && slot.image == desc.image) {
                                life.slot = j;
                                break;
                            }
                        }
                    }
                    if (life.slot == slots.size())
                        slots.push_back({desc.image, life.last, desc.imported, transient});
                    else
                        slots[life.slot].last = life.last;
                }
                auto &state = slots[life.slot].access;
                bool depth = desc.image == GraphImage::ShadowDepth || desc.image == GraphImage::WindowDepth;
                auto next = (p.reads & r) ? GraphAccess::Sampled
                            : depth       ? GraphAccess::DepthWrite
                                          : GraphAccess::ColorWrite;
                // Reusing one physical image also requires ordering write-after-write.
                if (state != next || next != GraphAccess::Sampled)
                    transitions_.at(p.id).push_back({r, state, next});
                state = next;
            });
        }
    }

  public:
    // A zero output mask retains all passes for callers without explicit exports.
    explicit RenderGraph(std::span<const PassDescription> passes,
                         std::span<const ResourceDescription> declarations = sceneResources,
                         std::uint32_t outputs = 0) {
        if (passes.empty())
            throw std::invalid_argument("empty render graph");
        std::unordered_map<RenderResource, ResourceDescription> resources;
        std::uint32_t declared = 0, imports = 0;
        for (auto desc : declarations) {
            if (!std::has_single_bit(std::uint32_t(desc.resource)) ||
                !resources.emplace(desc.resource, desc).second)
                throw std::invalid_argument("invalid image version");
            declared |= desc.resource;
            if (desc.imported != GraphAccess::Undefined)
                imports |= desc.resource;
        }
        sort(passes, declared, imports, outputs);
        schedule(resources, outputs);
    }
    std::span<const PassId> executionOrder() const { return order_; }
    std::span<const GraphTransition> transitions(PassId pass) const { return transitions_.at(pass); }
    ResourceLifetime lifetime(RenderResource r) const { return lifetimes_.at(r); }
    bool uses(RenderResource resource) const { return lifetimes_.contains(resource); }
    bool reads(PassId pass, RenderResource resource) const {
        return std::ranges::any_of(live_, [&](const auto &p) {
            return p.id == pass && (p.reads & resource);
        });
    }

    std::string dot() const {
        std::string result = "digraph RenderGraph {\n";
        for (auto p : live_) {
            const auto node = "p" + std::to_string(static_cast<unsigned>(p.id));
            std::string label;
            switch (p.id) {
            case PassId::Triangle:
                label = "Triangle";
                break;
            case PassId::Shadow:
                label = "Shadow";
                break;
            case PassId::Opaque:
                label = "Opaque";
                break;
            case PassId::Tone:
                label = "Tone";
                break;
            default:
                label = optical(p.id) ? opticalNames[opticalIndex(p.id)] : node;
                break;
            }
            result += node + " [shape=box,label=\"" + label + "\"];\n";
            each(p.reads | p.writes, [&](auto r) {
                auto id = "r" + std::to_string(r);
                auto life = lifetime(r);
                if (order_[life.first] == p.id)
                    result += id + " [label=\"" + id + " [" + std::to_string(life.first) + "," +
                              std::to_string(life.last) + "] slot " + std::to_string(life.slot) + "\"];\n";
                result += (p.reads & r ? id + " -> " + node : node + " -> " + id) + ";\n";
            });
        }
        return result + "}\n";
    }
};

inline RenderGraph makeSceneGraph(bool triangle, bool depthPost = false,
                                  const OpticalSettings &settings = OpticalSettings::off()) {
    if (triangle) {
        constexpr std::array calibration{PassDescription{PassId::Triangle, 0, Color}};
        return RenderGraph{calibration, sceneResources, Color};
    }
    const bool ao = settings.gtao || settings.contact;
    const bool bloom = settings.bloom > 0;
    const bool meter = settings.autoExposure;
    std::uint32_t inputs = Hdr;
    if (depthPost || ao) inputs |= Depth | SkinSpecular;
    const bool transport = useTransport(settings);
    if (transport) inputs |= Resolved;
    if (ao) inputs |= AoMap;
    if (bloom) inputs |= Scatter0;
    if (meter) inputs |= Adapted;
    std::array<PassDescription, 3 + opticalCount> passes{};
    passes[0] = {PassId::Shadow, 0, ShadowMap};
    passes[1] = {PassId::Opaque, ShadowMap, Hdr | SkinSpecular | Depth | (transport ? unsigned(SurfaceData) : 0u)};
    passes[2] = {PassId::Tone, inputs, Color};
    std::array<ResourceDescription, transportResources.size() + opticalCount + 2> resources{};
    std::ranges::copy(transportResources, resources.begin());
    resources[resources.size()-2] = {History, GraphImage::Meter, GraphAccess::Sampled};
    resources.back() = {TemporalHistory, GraphImage::Temporal, GraphAccess::Sampled};
    constexpr GraphImage formats[]{GraphImage::Half, GraphImage::Meter, GraphImage::Half,
        GraphImage::Quarter, GraphImage::Eighth, GraphImage::Sixteenth, GraphImage::ThirtySecond,
        GraphImage::Sixteenth, GraphImage::Eighth, GraphImage::Quarter, GraphImage::Half,
        GraphImage::Half, GraphImage::Quarter, GraphImage::Eighth, GraphImage::Sixteenth,
        GraphImage::ThirtySecond, GraphImage::Half, GraphImage::Half, GraphImage::Temporal};
    // Declare the complete chain and let output reachability prune disabled branches.
    for (auto pass : opticalPasses) {
        const auto i = opticalIndex(pass);
        const auto bindings = opticalInputs(pass);
        const auto transportReads = [&] {
            // A shared PSO statically uses these descriptors even when a uniform
            // branch selects a depth reduction instead of a ray query.
            unsigned mask = Hdr | Depth | ShadowMap;
            if (transport) mask |= SurfaceData;
            if (pass == PassId::Resolve) {
                if (ao) mask |= AoMap | SkinSpecular;
                if (settings.ssr) mask |= Reflections;
                if (settings.volumetrics) mask |= Shafts;
                if (settings.taa && !settings.instant) mask |= TemporalHistory;
            } else {
                for (auto resource : bindings) mask |= resource;
            }
            return mask;
        };
        const auto reads = stageTwo(pass) ? transportReads()
                         : pass == PassId::Occlusion ? std::uint32_t(Depth)
                         : pass == PassId::Exposure ? Hdr | History
                         : pass >= PassId::Up3 ? bindings[0] | bindings[1]
                         : std::uint32_t(bindings[0]);
        passes[3 + i] = {pass, reads, opticalOutput(pass)};
        resources[transportResources.size() + i] = {opticalOutput(pass), formats[i]};
    }
    return RenderGraph{passes, resources, Color};
}
} // namespace omg
