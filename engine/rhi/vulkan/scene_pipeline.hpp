#pragma once

#include "engine/renderer/mesh.hpp"
#include "engine/renderer/render_graph.hpp"
#include "engine/rhi/vulkan/scene_resources.hpp"
#include <map>
#include <optional>
#include <stdexcept>

namespace omg::scene_detail {
enum class Variant { Standard, Pbr, PbrBlend, Cutout, CutoutShadow, StrandFringe, Interior, InteriorTransition,
                     Glass, Weather, Overlay, DepthPost, PlanetTone, Occlusion, Exposure, Bloom, Transport };
inline Variant opticalVariant(PassId pass) {
    return stageTwo(pass) ? Variant::Transport
         : pass == PassId::Occlusion ? Variant::Occlusion
         : pass == PassId::Exposure ? Variant::Exposure : Variant::Bloom;
}
inline VkPipeline makePipeline(VkDevice device, const std::filesystem::path &shaderRoot,
                               VkPipelineLayout layout, VkFormat color, PassId pass,
                               bool reverse = false, bool transition = false,
                               Variant variant = Variant::Standard, bool skinned = false) {
    const bool overlay = variant == Variant::Overlay;
    const bool glass = variant == Variant::Glass || variant == Variant::Weather || variant == Variant::PbrBlend;
    const bool fringe = variant == Variant::StrandFringe;
    const bool tone = pass == PassId::Tone;
    const bool triangle = pass == PassId::Triangle || tone;
    static_assert(sizeof(Vertex) == 68 && offsetof(Vertex, tangent) == 52);
    static_assert(sizeof(glm::mat4) == 64);
    const bool shadow = pass == PassId::Shadow;
    const bool cutoutShadow = variant == Variant::CutoutShadow;
    Shader vertex(device, shaderRoot, skinned ? (cutoutShadow ? "shadow_cutout_skin.vert.spv"
                                     : shadow ? "shadow_skin.vert.spv" : "mesh_skin.vert.spv")
                          : cutoutShadow ? "shadow_cutout.vert.spv"
                          : overlay    ? "overlay.vert.spv"
                          : tone       ? "tone.vert.spv"
                          : triangle ? "triangle.vert.spv"
                          : shadow   ? "shadow.vert.spv"
                                     : "mesh.vert.spv");
    std::optional<Shader> fragment;
    if (cutoutShadow)
        fragment.emplace(device, shaderRoot, "shadow_cutout.frag.spv");
    else if (variant == Variant::Pbr || variant == Variant::PbrBlend)
        fragment.emplace(device, shaderRoot, transition ? "pbr_mask.frag.spv" : "pbr.frag.spv");
    else if (fringe || variant == Variant::Cutout)
        fragment.emplace(device, shaderRoot, "mesh_cutout.frag.spv");
    else if (overlay)
        fragment.emplace(device, shaderRoot, "overlay.frag.spv");
    else if (variant == Variant::Occlusion)
        fragment.emplace(device, shaderRoot, "occlusion.frag.spv");
    else if (variant == Variant::Exposure)
        fragment.emplace(device, shaderRoot, "exposure.frag.spv");
    else if (variant == Variant::Transport)
        fragment.emplace(device, shaderRoot, "transport.frag.spv");
    else if (variant == Variant::Bloom)
        fragment.emplace(device, shaderRoot, "bloom.frag.spv");
    else if (variant == Variant::PlanetTone)
        fragment.emplace(device, shaderRoot, "planet_tone.frag.spv");
    else if (variant == Variant::DepthPost)
        fragment.emplace(device, shaderRoot, "walk_tone.frag.spv");
    else if (variant == Variant::Interior)
        fragment.emplace(device, shaderRoot, "home.frag.spv");
    else if (glass || variant == Variant::InteriorTransition)
        fragment.emplace(device, shaderRoot, "home_transition.frag.spv");
    else if (transition)
        fragment.emplace(device, shaderRoot, shadow ? "coverage.frag.spv" : "transition.frag.spv");
    else if (!shadow)
        fragment.emplace(device, shaderRoot, tone ? "tone.frag.spv" : triangle ? "triangle.frag.spv" : "mesh.frag.spv");
    std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertex.module;
    stages[0].pName = "main";
    // The same cutout module serves opaque cores and translucent tips.
    const VkBool32 enableFringe = VK_TRUE;
    const VkSpecializationMapEntry entry{0, 0, sizeof(enableFringe)};
    const VkSpecializationInfo spec{1, &entry, sizeof(enableFringe), &enableFringe};
    if (fragment) {
        stages[1] = stages[0];
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = fragment->module;
        if (fringe) stages[1].pSpecializationInfo = &spec;
    }
    const std::array bindings{
        VkVertexInputBindingDescription{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX},
        VkVertexInputBindingDescription{1, sizeof(glm::mat4), VK_VERTEX_INPUT_RATE_INSTANCE},
        VkVertexInputBindingDescription{2, sizeof(SkinVertex), VK_VERTEX_INPUT_RATE_VERTEX}};
    constexpr auto instanceAttr = [](std::uint32_t column) {
        return VkVertexInputAttributeDescription{6 + column, 1, VK_FORMAT_R32G32B32A32_SFLOAT,
                                                 column * 16};
    };
    const std::array attrs{
        VkVertexInputAttributeDescription{0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, position)},
        VkVertexInputAttributeDescription{1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, normal)},
        VkVertexInputAttributeDescription{2, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, albedo)},
        VkVertexInputAttributeDescription{3, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, metalRough)},
        VkVertexInputAttributeDescription{4, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, uv)},
        VkVertexInputAttributeDescription{5, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, tangent)},
        instanceAttr(0), instanceAttr(1), instanceAttr(2), instanceAttr(3),
        VkVertexInputAttributeDescription{10, 2, VK_FORMAT_R16G16B16A16_UINT, offsetof(SkinVertex, joints)},
        VkVertexInputAttributeDescription{11, 2, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(SkinVertex, weights)}};
    // Skip the first two attributes for ordinary shadow casters and the last one for opaque depth.
    const std::array shadowAttrs{attrs[10], attrs[11], attrs.front(), instanceAttr(0), instanceAttr(1),
                                instanceAttr(2), instanceAttr(3), attrs[3], attrs[4]};
    VkPipelineVertexInputStateCreateInfo input{};
    input.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    if (!triangle) {
        input.vertexBindingDescriptionCount = skinned ? 3u : 2u;
        input.pVertexBindingDescriptions = bindings.data();
        const unsigned skip = skinned ? 0u : 2u;
        input.vertexAttributeDescriptionCount =
            static_cast<std::uint32_t>(shadow ? shadowAttrs.size() - !cutoutShadow : attrs.size()) - skip;
        input.pVertexAttributeDescriptions = shadow ? shadowAttrs.data() + skip : attrs.data();
    }
    VkPipelineInputAssemblyStateCreateInfo assembly{};
    assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{};
    viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;
    const VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{};
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = states;
    VkPipelineRasterizationStateCreateInfo raster{};
    raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.lineWidth = 1.f;
    // Cover the depth gradient across the shadow filter footprint.
    raster.depthBiasEnable = shadow;
    raster.depthBiasConstantFactor = 2.f;
    raster.depthBiasSlopeFactor = 2.5f;
    VkPipelineMultisampleStateCreateInfo samples{};
    samples.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depth{};
    depth.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depth.depthTestEnable = !triangle;
    depth.depthWriteEnable = !triangle && !glass && !fringe;
    depth.depthCompareOp = reverse ? VK_COMPARE_OP_GREATER : VK_COMPARE_OP_LESS;
    VkPipelineColorBlendAttachmentState blendAttachment{};
    blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                     VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    if (glass || overlay || fringe) {
        blendAttachment.blendEnable = VK_TRUE;
        // Keep underlying HDR material tags out of the puddle range,
        // even with overlapping wisps. Auxiliary R integrates sky coverage.
        if (fringe) blendAttachment.alphaBlendOp = VK_BLEND_OP_MAX;
        blendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        blendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    }
    VkPipelineColorBlendStateCreateInfo blend{};
    blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    // The first alpha retains material tags, the second marks hair coverage.
    // Encoded surface parameters belong to the frontmost fragment, even on glass.
    VkPipelineColorBlendAttachmentState surface{};
    surface.colorWriteMask = variant == Variant::Weather || variant == Variant::PbrBlend ? 0 : blendAttachment.colorWriteMask;
    std::array blendStates{blendAttachment, blendAttachment, surface};
    // Source-over does not replace the opaque receiver used for AO and reprojection.
    if (variant == Variant::PbrBlend) blendStates[1].colorWriteMask = 0;
    const std::array colorFormats{color, color, opticalFormat};
    blend.attachmentCount = shadow ? 0u : pass == PassId::Opaque ? 3u : 1u;
    blend.pAttachments = blendStates.data();
    VkPipelineRenderingCreateInfo formats{};
    formats.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    formats.colorAttachmentCount = blend.attachmentCount;
    formats.pColorAttachmentFormats = colorFormats.data();
    formats.depthAttachmentFormat = triangle ? VK_FORMAT_UNDEFINED : VK_FORMAT_D32_SFLOAT;
    VkGraphicsPipelineCreateInfo pipeline{};
    pipeline.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipeline.pNext = &formats;
    pipeline.stageCount = fragment ? 2u : 1u;
    pipeline.pStages = stages.data();
    pipeline.pVertexInputState = &input;
    pipeline.pInputAssemblyState = &assembly;
    pipeline.pViewportState = &viewport;
    pipeline.pRasterizationState = &raster;
    pipeline.pMultisampleState = &samples;
    pipeline.pDepthStencilState = &depth;
    pipeline.pColorBlendState = &blend;
    pipeline.pDynamicState = &dynamic;
    pipeline.layout = layout;
    VkPipeline result{};
    check(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipeline, nullptr, &result),
          "create graphics pipeline");
    return result;
}
} // namespace omg::scene_detail

#include <iostream>
namespace omg::scene_detail {
struct Pipelines {
    struct Key {
        PassId pass;
        bool reverse{}, transition{};
        Variant variant{};
        bool skinned{};
        auto operator<=>(const Key &) const = default;
    };
    std::map<Key, VkPipeline> cache;
    VkDevice device;
    std::filesystem::path shaderRoot;
    Pipelines(VkDevice dev, const std::filesystem::path &directory) : device(dev), shaderRoot(directory) {}
    Pipelines(const Pipelines &) = delete;
    ~Pipelines() {
        for (const auto &[_, pipeline] : cache)
            vkDestroyPipeline(device, pipeline, nullptr);
    }
    VkPipeline get(VkPipelineLayout layout, VkFormat display, Key key) {
        // The uniform selects the level of a reduction/upsample chain.
        if (stageTwo(key.pass)) key.pass = PassId::HiZ0;
        else if (key.variant == Variant::Bloom) key.pass = PassId::Down0;
        auto &slot = cache[key];
        if (!slot) {
            const auto format = key.pass == PassId::Opaque ? hdrFormat : optical(key.pass) ? opticalFormat : display;
            // Full-screen post effects use the same vertex layout as Tone.
            const auto pass = optical(key.pass) ? PassId::Tone : key.pass;
            slot = makePipeline(device, shaderRoot, layout, format, pass, key.reverse,
                                key.transition, key.variant, key.skinned);
        }
        return slot;
    }
#ifdef OMG_SHADER_RELOAD
    std::filesystem::file_time_type modified{};
    void poll(VkPipelineLayout layout, VkFormat format) {
        std::error_code error;
        const auto stamp = std::filesystem::last_write_time(shaderRoot / "manifest.json", error);
        if (error || stamp == modified)
            return;
        const bool initial = modified == std::filesystem::file_time_type{};
        modified = stamp;
        if (initial)
            return;
        try {
            // A bad replacement must not retire any working pipeline.
            Pipelines next(device, shaderRoot);
            for (const auto &[key, _] : cache) next.get(layout, format, key);
            cache.swap(next.cache);
            std::clog << "[Vulkan] reloaded scene pipelines\n";
        } catch (const std::exception &e) {
            std::cerr << "[Vulkan] retained previous pipelines: " << e.what() << '\n';
        }
    }
#endif
};
} // namespace omg::scene_detail
