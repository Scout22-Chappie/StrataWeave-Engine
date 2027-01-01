#include "resources.hpp"
#include "engine/rhi/draw_list.hpp"

namespace omg::dx {
constexpr UINT shadowSize = OMG_SHADOW_SIZE;
void Targets::create(ID3D12Device *device, UINT w, UINT h) {
    width = w;
    height = h;
    rtv.create(device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, firstPostRTV + UINT(optics.size()));
    optics = {};
    historyValid = false;
    temporal.reset();
    dsv.create(device, D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 2);
    localBytes = 0;
    shadow = {};
    z = {};
    color = {};
    specular = {};
    surface = {};
}

// Triangle frames only use the display target. Delay allocation so the
// optimized HDR and depth clear values come from the first real scene.
void Targets::createScene(ID3D12Device *device, const Frame &frame) {
    auto target = [&](Image &image, DXGI_FORMAT format, UINT index, UINT x, UINT y) {
        const bool isDepth = format == depth;
        D3D12_RESOURCE_DESC desc{D3D12_RESOURCE_DIMENSION_TEXTURE2D, 0, x, y, 1, 1,
            isDepth ? DXGI_FORMAT_R32_TYPELESS : format, {1,0}, D3D12_TEXTURE_LAYOUT_UNKNOWN,
            isDepth ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL : D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
        D3D12_CLEAR_VALUE clear{format};
        if (isDepth) clear.DepthStencil.Depth = index == 1 && frame.reverseNear > 0 ? 0.f : 1.f;
        else if (index == 2) {
            const auto c = clearColor(frame);
            std::copy_n(&c.x, 4, clear.Color);
        }
        image = {allocate(device, desc, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, &clear)};
        localBytes += bytes(device, image.resource.Get());
        if (isDepth) {
            D3D12_DEPTH_STENCIL_VIEW_DESC view{depth, D3D12_DSV_DIMENSION_TEXTURE2D};
            device->CreateDepthStencilView(image.resource.Get(), &view, dsv.cpu(index));
        } else device->CreateRenderTargetView(image.resource.Get(), nullptr, rtv.cpu(index));
    };
    target(shadow, depth, 0, shadowSize, shadowSize);
    target(z, depth, 1, width, height);
    target(color, hdr, 2, width, height);
    target(specular, hdr, 3, width, height);
    target(surface, opticalFormat, 4, width, height);
}

// A completed fence protects all views from the previous submission.
// History and Adapted exchange roles, never RTV descriptors in flight.
void Targets::prepareOptics(ID3D12Device *device, Commands *cmd, const RenderGraph &graph) {
    // Both rotating pairs may change roles below. Only retire the entire
    // pair if the pass disappeared, or its reader when history is disabled.
    auto release = [&](UINT i) {
        if (auto &image = optics[i]; image.resource) {
            localBytes -= bytes(device, image.resource.Get());
            image = {};
        }
    };
    for (auto pass : opticalPasses)
        if (!graph.uses(opticalOutput(pass))) release(slot(opticalOutput(pass)));
    if (!graph.uses(History)) release(slot(History));
    if (!graph.uses(TemporalHistory)) release(slot(TemporalHistory));
    for (auto pass : graph.executionOrder()) {
        if (!optical(pass)) continue;
        const auto allocateTarget = [&](UINT i) {
            if (optics[i].resource) return;
            const D3D12_RESOURCE_DESC desc{D3D12_RESOURCE_DIMENSION_TEXTURE2D, 0,
                opticalExtent(pass, width), opticalExtent(pass, height), 1, 1, opticalFormat,
                {1, 0}, D3D12_TEXTURE_LAYOUT_UNKNOWN, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
            auto &image = optics[i];
            image.resource = allocate(device, desc, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON);
            localBytes += bytes(device, image.resource.Get());
            device->CreateRenderTargetView(image.resource.Get(), nullptr, rtv.cpu(firstPostRTV + i));
        };
        // Rotate only an active history. Exposure and temporal resolve
        // are independently pruned and use different image extents.
        auto rotate = [&](UINT &writer, RenderResource history) {
            writer = slot(history);
            const auto reader = slot(history);
            allocateTarget(reader);
            optics[reader].transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        };
        if (pass == PassId::Exposure) rotate(exposureSlot, History);
        if (pass == PassId::Resolve && graph.reads(pass, TemporalHistory)) rotate(resolveSlot, TemporalHistory);
        allocateTarget(slot(opticalOutput(pass)));
    }
}

void Targets::begin(Commands *cmd, const Frame &frame, PassId pass, Image &output, UINT index) {
    for (auto t : frame.graph().transitions(pass)) {
        Image &target = t.resource == Color ? output : t.resource == Depth ? z : t.resource == ShadowMap
                       ? shadow : t.resource == Hdr ? color : t.resource == SkinSpecular
                       ? specular : t.resource == SurfaceData ? surface : optics[slot(t.resource)];
        target.transition(cmd, t.after == GraphAccess::Sampled ? D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE
                             : t.after == GraphAccess::DepthWrite ? D3D12_RESOURCE_STATE_DEPTH_WRITE
                             : D3D12_RESOURCE_STATE_RENDER_TARGET);
    }
    bool sun = pass == PassId::Shadow, mesh = pass == PassId::Opaque;
    // The opaque PSO still emits three targets in the original graph, which
    // has no downstream consumer and thus no logical SurfaceData resource.
    if (mesh && !useTransport(frame.optics()))
        surface.transition(cmd, D3D12_RESOURCE_STATE_RENDER_TARGET);
    UINT w = sun ? shadowSize : width, h = sun ? shadowSize : height;
    if (optical(pass)) {
        w = opticalExtent(pass, width);
        h = opticalExtent(pass, height);
        index = firstPostRTV + slot(opticalOutput(pass));
    }
    D3D12_VIEWPORT viewport{0,0,float(w),float(h),0,1};
    D3D12_RECT scissor{0,0,LONG(w),LONG(h)};
    cmd->RSSetViewports(1, &viewport);
    cmd->RSSetScissorRects(1, &scissor);
    auto ds = dsv.cpu(sun ? 0 : 1);
    auto rt = rtv.cpu(mesh ? 2 : index);
    cmd->OMSetRenderTargets(sun ? 0 : mesh ? 3 : 1, sun ? nullptr : &rt, TRUE, sun || mesh ? &ds : nullptr);
    if (sun || mesh)
        cmd->ClearDepthStencilView(ds, D3D12_CLEAR_FLAG_DEPTH, mesh && frame.reverseNear > 0 ? 0.f : 1.f, 0, 0, nullptr);
    if (mesh || pass == PassId::Triangle) {
        const auto clear = clearColor(frame);
        cmd->ClearRenderTargetView(rt, &clear.x, 0, nullptr);
        constexpr float black[4]{};
        if (mesh) {
            cmd->ClearRenderTargetView(rtv.cpu(3), black, 0, nullptr);
            cmd->ClearRenderTargetView(rtv.cpu(4), black, 0, nullptr);
        }
    }
}

struct Scene::Impl {
    Uploads uploads;
    Geometry geometry;
    Materials materials;
    Pipelines pipelines;
    Resource uniforms, transforms, hud, palette;
    // Fence completion precedes prepare(). Keep frequently updated buffers
    // across frames, separate from one-shot mesh and image transfer sources.
    ID3D12Resource *reserve(Resource &resource, UINT size) {
        if (!resource || resource->GetDesc().Width < size)
            resource = buffer(uploads.device, std::bit_ceil(size), D3D12_HEAP_TYPE_UPLOAD);
        return resource.Get();
    }
    scene_detail::DrawList draws;
    Impl(ID3D12Device *dev, const std::filesystem::path &shaderRoot)
        : uploads{dev}, materials(dev), pipelines(dev, shaderRoot) {}

    void prepare(Commands *cmd, const Frame &frame, Targets &targets, RenderStats &stats) {
        stats.uploadMs = 0;
        uploads.staging.clear();
        stats.uploads = stats.draws = 0;
        stats.visible = frame.triangle() ? 0 : frame.visible;
        stats.culled = frame.triangle() ? 0 : frame.culled;
        stats.meshBytes = stats.skinUploadBytes = stats.paletteBytes = 0;
        if (!frame.triangle() && !targets.color.resource) targets.createScene(uploads.device, frame);
        targets.prepareOptics(uploads.device, cmd, frame.graph());
        stats.deviceLocalBytes = targets.localBytes;
        geometry.begin();
        materials.begin();
        if (!frame.triangle()) {
            draws.prepare(frame);
            targets.temporal.begin(frame, targets.width, targets.height);
            auto u = targets.temporal.uniforms(frame);
            auto *scene = reserve(uniforms, sizeof(u));
            std::memcpy(Mapping(scene).data, &u, sizeof(u));
            cmd->SetGraphicsRootConstantBufferView(0, scene->GetGPUVirtualAddress());
            for (auto &mesh : frame.residentMeshes) geometry.pin(cmd, uploads, mesh, stats);
            for (auto &d : frame.draws) {
                if (!d.visible && !(d.castsShadow && frame.shadows)) continue;
                geometry.pin(cmd, uploads, d.mesh, stats);
                if (d.material.textured()) materials.use(cmd, uploads, d.material);
            }
            if (frame.uiOverlay) {
                frame.uiOverlay->validate();
                materials.use(cmd, uploads, Material{.albedoMap = frame.uiOverlay});
            }
            if (!frame.joints.empty()) {
                const auto bytes = frame.joints.size() * sizeof(glm::mat4);
                if (bytes > (1ull << 31))
                    throw std::length_error("joint palette exceeds upload buffer capacity");
                auto *data = reserve(palette, UINT(bytes));
                std::memcpy(Mapping(data).data, frame.joints.data(), bytes);
                cmd->SetGraphicsRootShaderResourceView(5, data->GetGPUVirtualAddress());
                stats.paletteBytes = bytes;
            }
            const auto instances = draws.instances();
            UINT size = UINT(instances.size_bytes());
            auto *data = reserve(transforms, size);
            std::memcpy(Mapping(data).data, instances.data(), size);
            D3D12_VERTEX_BUFFER_VIEW view{data->GetGPUVirtualAddress(), size, sizeof(glm::mat4)};
            cmd->IASetVertexBuffers(1, 1, &view);
        }
        geometry.finish(cmd, uploads.device, stats);
        stats.deviceLocalBytes += stats.meshBytes;
        ID3D12Resource *overlay{};
        UINT pixels{};
        if (!frame.triangle() && frame.overlay && !frame.overlay->patches.empty()) {
            for (auto &p : frame.overlay->patches) {
                if (!p.width || !p.height || UINT64(p.width)*p.height != p.pixels.size() ||
                    p.pixels.size() > Overlay::maxPixels - pixels)
                    throw std::invalid_argument("invalid overlay footprint");
                pixels += UINT(p.pixels.size());
            }
            overlay = reserve(hud, pixels * 4);
            Mapping map(overlay);
            auto *dst = map.data;
            for (auto &p : frame.overlay->patches) {
                std::memcpy(dst, p.pixels.data(), p.pixels.size()*4);
                dst += p.pixels.size()*4;
            }
        }
        materials.finish(cmd, uploads, targets, overlay, pixels, stats);
        stats.allocatedBytes = stats.deviceLocalBytes + materials.uiStagingBytes(uploads.device);
        for (auto *dynamic : {uniforms.Get(), transforms.Get(), hud.Get(), palette.Get()})
            if (dynamic) stats.allocatedBytes += bytes(uploads.device, dynamic);
        for (auto &staging : uploads.staging) stats.allocatedBytes += bytes(uploads.device, staging.Get());
    }

    void draw(Commands *cmd, const Frame &frame, PassId pass, Targets &targets, RenderStats &stats) {
        if (optical(pass) || pass == PassId::Tone)
            materials.bindOptics(cmd, uploads.device, targets, frame.graph(), pass);
        if (optical(pass)) {
            materials.bind(cmd, {});
            const auto data = targets.temporal.post(pass, targets.width, targets.height, targets.historyValid);
            cmd->SetGraphicsRoot32BitConstants(1, sizeof(data)/4, &data, 0);
            cmd->SetPipelineState(pipelines.get({.pass = pass}));
            cmd->DrawInstanced(3, 1, 0, 0);
            ++stats.draws;
            return;
        }
        if (pass == PassId::Triangle || pass == PassId::Tone) {
            materials.bind(cmd, Material{.albedoMap = pass == PassId::Tone ? frame.uiOverlay : nullptr});
            if (pass == PassId::Tone) {
                scene_detail::ObjectData tone{};
                tone.factors.x = frame.uiOverlay ? 1.f : 0.f;
                cmd->SetGraphicsRoot32BitConstants(1, sizeof(tone)/4, &tone, 0);
            }
            cmd->SetPipelineState(pipelines.get({.pass = pass, .walk = frame.depthPost(),
                .planetTone = !frame.depthPost() && frame.graph().reads(pass, Depth)}));
            cmd->DrawInstanced(3, 1, 0, 0);
            ++stats.draws;
            if (pass == PassId::Tone && frame.overlay && !frame.overlay->patches.empty()) {
                cmd->SetPipelineState(pipelines.get({.pass = pass, .overlay = true}));
                scene_detail::ObjectData data{};
                glm::vec2 size{targets.width, targets.height};
                UINT start{};
                for (auto &p : frame.overlay->patches) {
                    if (p.x < targets.width && p.y < targets.height) {
                        data.baseMetal = {glm::vec2(p.x,p.y) / size, glm::vec2(p.width,p.height) / size};
                        data.factors.x = float(p.height);
                        data.climate = {p.x, p.y, p.width, start};
                        cmd->SetGraphicsRoot32BitConstants(1, sizeof(data)/4, &data, 0);
                        cmd->DrawInstanced(6, 1, 0, 0);
                        ++stats.draws;
                    }
                    start += UINT(p.pixels.size());
                }
            }
            return;
        }
        const bool shadow = pass == PassId::Shadow;
        ID3D12PipelineState *bound{};
        draws.each(frame, shadow, [&](const Draw &d, UINT first, UINT count) {
            const auto &m = d.material;
            auto pipeline = pipelines.get({.pass = pass, .reverse = !shadow && frame.reverseNear > 0,
                .transition = !d.coverage.full(), .cutout = m.alphaCutoff > 0, .fringe = !shadow && d.strandFringe,
                .interior = !shadow && m.model != Material::Model::Standard && m.model != Material::Model::Pbr,
                .blend = !shadow && m.blended(), .skinned = d.jointCount != 0,
                .weather = !shadow && m.model == Material::Model::Weather, .pbr = !shadow && m.model == Material::Model::Pbr});
            if (pipeline != bound) cmd->SetPipelineState(bound = pipeline);
            materials.bind(cmd, m);
            geometry.bind(cmd, d.mesh.get());
            auto data = shadow ? scene_detail::objectData(d) : targets.temporal.object(d);
            UINT base[]{0, first};
            cmd->SetGraphicsRoot32BitConstants(1, sizeof(data)/4, &data, 0);
            cmd->SetGraphicsRoot32BitConstants(2, 2, base, 0);
            cmd->DrawIndexedInstanced(d.count, count, d.first, 0, first);
            ++stats.draws;
        });
    }
};

Scene::Scene(ID3D12Device *device, const std::filesystem::path &shaderRoot)
    : impl(std::make_unique<Impl>(device, shaderRoot)) {}
Scene::~Scene() = default;
void Scene::record(Commands *cmd, const Frame &frame, Targets &targets, Image &output, UINT index,
                   RenderStats &stats, ID3D12QueryHeap *queries) {
    auto stamp = [&](UINT i) { cmd->EndQuery(queries, D3D12_QUERY_TYPE_TIMESTAMP, i); };
    cmd->SetGraphicsRootSignature(impl->pipelines.root.Get());
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    if (frame.triangle()) targets.temporal.reset();
    else stamp(6);
    impl->prepare(cmd, frame, targets, stats);
    if (!frame.triangle()) stamp(7);
    UINT next = 10;
    for (auto pass : frame.graph().executionOrder()) {
        UINT query = pass == PassId::Shadow ? 2 : pass == PassId::Opaque ? 4
                   : pass == PassId::Tone ? 8 : optical(pass) ? next : 0;
        if (optical(pass)) next += 2;
        if (query) stamp(query);
        targets.begin(cmd, frame, pass, output, index);
        impl->draw(cmd, frame, pass, targets, stats);
        if (query) stamp(query + 1);
    }
    targets.historyValid = frame.graph().reads(PassId::Tone, Adapted);
}
} // namespace omg::dx
