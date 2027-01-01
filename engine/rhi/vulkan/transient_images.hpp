#pragma once
#include "engine/renderer/render_graph.hpp"
#include "scene_pipeline.hpp"
#include <memory>

namespace omg::scene_detail {
constexpr VkExtent2D shadowExtent{OMG_SHADOW_SIZE, OMG_SHADOW_SIZE};

// One allocation per compiled slot. The device waits for all previous uses
// before resize. Keep fixed-size images across window changes.
class TransientImages {
    const RenderGraph plan = makeSceneGraph(false, false, OpticalSettings{});
    std::vector<std::unique_ptr<Image>> slots;
    // Bloom levels overlap their same-size upsample on its read/write pass.
    // Cache distinct allocations by resource bit, never alias those pairs.
    std::array<std::unique_ptr<Image>, 32> optics{};

    static unsigned index(RenderResource id) {
        return static_cast<unsigned>(std::countr_zero(static_cast<uint32_t>(id)));
    }

  public:
    const Image &get(RenderResource id) const {
        if (id == ShadowMap || id == Depth || id == Hdr || id == SkinSpecular || id == SurfaceData)
            return *slots.at(plan.lifetime(id).slot);
        return *optics[index(id)];
    }
    // Last frame's GPU uses have completed. Keep only graph-reachable images;
    // active descriptors will be rewritten by prepareOptics before submission.
    void retire(const RenderGraph &graph) {
        for (auto pass : opticalPasses) {
            const auto id = opticalOutput(pass);
            if (!graph.uses(id)) optics[index(id)].reset();
        }
        for (auto id : {History, TemporalHistory})
            if (!graph.uses(id)) optics[index(id)].reset();
    }
    // Tone has already transitioned last frame's output to sampled layout.
    // Exchange views before recording descriptors, after the submission fence.
    void prepareOptical(VkPhysicalDevice adapter, VkDevice device, VkCommandBuffer cmd,
                        VkExtent2D extent, PassId pass, bool historyValid, bool resolveValid,
                        const RenderGraph &graph) {
        const VkExtent2D size{opticalExtent(pass, extent.width), opticalExtent(pass, extent.height)};
        auto ensure = [&](RenderResource id) {
            auto &image = optics[index(id)];
            if (!image) {
                image = std::make_unique<Image>();
                image->create(adapter, device, opticalFormat, size,
                              VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                              VK_IMAGE_ASPECT_COLOR_BIT);
            }
        };
        ensure(opticalOutput(pass));
        auto exchange = [&](RenderResource previous, bool valid) {
            ensure(previous);
            if (valid)
                std::swap(optics[index(previous)], optics[index(opticalOutput(pass))]);
            else
                transition(cmd, get(previous).handle, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                           VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, 0,
                           VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        };
        if (pass == PassId::Exposure)
            exchange(History, historyValid);
        if (pass == PassId::Resolve && graph.reads(pass, TemporalHistory))
            exchange(TemporalHistory, resolveValid);
    }
    VkDeviceSize bytes() const {
        VkDeviceSize result{};
        for (const auto &image : slots)
            if (image)
                result += image->allocated;
        for (const auto &image : optics)
            if (image)
                result += image->allocated;
        return result;
    }
    void resize(VkPhysicalDevice adapter, VkDevice device, VkExtent2D extent) {
        std::vector<std::unique_ptr<Image>> next(transportResources.size());
        for (auto desc : transportResources) {
            if (desc.image == GraphImage::Display)
                continue;
            const auto slot = plan.lifetime(desc.resource).slot;
            if (next.at(slot))
                continue;
            const bool shadow = desc.image == GraphImage::ShadowDepth;
            const bool surface = desc.image == GraphImage::Surface;
            const bool color = desc.image == GraphImage::WindowHdr || surface;
            if (shadow && !slots.empty())
                continue;
            auto &image = next[slot];
            image = std::make_unique<Image>();
            VkImageUsageFlags usage =
                color ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
            // D32 is also read by the optional depth-aware tone pass.
            usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
            image->create(adapter, device, surface ? opticalFormat : color ? hdrFormat : VK_FORMAT_D32_SFLOAT,
                          shadow ? shadowExtent : extent, usage,
                          color ? VK_IMAGE_ASPECT_COLOR_BIT : VK_IMAGE_ASPECT_DEPTH_BIT);
        }
        if (!slots.empty()) {
            auto slot = plan.lifetime(ShadowMap).slot;
            next[slot] = std::move(slots[slot]);
        }
        slots.swap(next);
        optics = {};
        std::clog << "[Vulkan] HDR + skin specular MRT VK_FORMAT_R32G32B32A32_SFLOAT "
                  << extent.width << 'x' << extent.height << ", surface VK_FORMAT_R16G16B16A16_SFLOAT\n";
    }
};
} // namespace omg::scene_detail
