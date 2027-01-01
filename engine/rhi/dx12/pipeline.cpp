#include "backend.hpp"
#include "engine/resources/paths.hpp"
#include <fstream>

namespace omg::dx {
Pipelines::Pipelines(ID3D12Device *dev, const std::filesystem::path &directory)
    : device(dev), shaderRoot(directory) {
    // Scene, per-draw constants, base vertex/instance, then t1..8 and s1..8.
    D3D12_ROOT_PARAMETER params[7]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    params[0].Descriptor = {0, 0};
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[1].Constants = {1, 0, sizeof(scene_detail::ObjectData) / 4};
    params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[2].Constants = {2, 0, 2};
    params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
    const D3D12_DESCRIPTOR_RANGE ranges[]{{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 8, 1},
                                          {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, 8, 1}};
    for (UINT i = 0; i < 2; ++i) {
        params[i + 3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[i + 3].DescriptorTable = {1, &ranges[i]};
        params[i + 3].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    }
    // The skinned vertex variants read one frame-local ByteAddressBuffer.
    params[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    params[5].Descriptor = {9, 0};
    params[5].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
    const D3D12_DESCRIPTOR_RANGE post{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, postDescriptors, 10};
    params[6].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[6].DescriptorTable = {1, &post};
    params[6].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_STATIC_SAMPLER_DESC linear[postDescriptors]{};
    for (UINT i = 0; i < postDescriptors; ++i) {
        auto &s = linear[i];
        s.ShaderRegister = 10 + i;
        s.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        s.AddressU = s.AddressV = s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        s.MaxAnisotropy = 1;
        s.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
        s.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    }
    D3D12_ROOT_SIGNATURE_DESC desc{7, params, postDescriptors, linear,
                                   D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};
    ComPtr<ID3DBlob> blob, error;
    check(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error), "serialize root signature");
    check(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                      IID_PPV_ARGS(&root)), "create root signature");
}

static std::vector<char> shader(const std::filesystem::path &directory, const char *name) {
    auto path = directory / (std::string(name) + ".dxil");
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) throw std::runtime_error("Cannot open DXIL: " + resourceName(path));
    const std::streamoff size = file.tellg();
    if (size <= 0) throw std::runtime_error("Invalid DXIL: " + resourceName(path));
    std::vector<char> data(static_cast<size_t>(size));
    if (!file.seekg(0).read(data.data(), size))
        throw std::runtime_error("Cannot read " + resourceName(path));
    return data;
}
ComPtr<ID3D12PipelineState> Pipelines::create(PipelineKey k) {
    const bool shadow = k.pass == PassId::Shadow, opaque = k.pass == PassId::Opaque;
    const bool mesh = shadow || opaque;
    const char *vertex = shadow ? (k.cutout ? "shadow_cutout.vert" : "shadow.vert")
                       : opaque ? "mesh.vert" : k.overlay ? "overlay.vert"
                       : k.pass == PassId::Tone || optical(k.pass) ? "tone.vert" : "triangle.vert";
    if (k.skinned)
        vertex = shadow ? (k.cutout ? "shadow_cutout_skin.vert" : "shadow_skin.vert") : "mesh_skin.vert";
    auto vs = shader(shaderRoot, vertex);
    std::vector<char> ps;
    if (!shadow || k.cutout || k.transition)
        ps = shader(shaderRoot, shadow ? (k.cutout ? "shadow_cutout.frag" : "coverage.frag")
                    : k.overlay ? "overlay.frag" : k.pass == PassId::Triangle ? "triangle.frag"
                    : k.pass == PassId::Occlusion ? "occlusion.frag"
                    : k.pass == PassId::Exposure ? "exposure.frag"
                    : stageTwo(k.pass) ? "transport.frag"
                    : optical(k.pass) ? "bloom.frag"
                    : k.planetTone ? "planet_tone.frag"
                    : !opaque ? (k.walk ? "walk_tone.frag" : "tone.frag")
                    : k.pbr ? (k.cutout || k.transition ? "pbr_mask.frag" : "pbr.frag")
                    : k.fringe ? "strand.frag" : k.cutout ? "mesh_cutout.frag"
                    : k.interior ? (k.blend || k.transition ? "home_transition.frag" : "home.frag")
                    : k.transition ? "transition.frag" : "mesh.frag");
    D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
    p.pRootSignature = root.Get();
    p.VS = {vs.data(), vs.size()};
    if (!ps.empty()) p.PS = {ps.data(), ps.size()};
    static_assert(sizeof(Vertex) == 68 && offsetof(Vertex, tangent) == 52 && sizeof(glm::mat4) == 64);
    std::vector<D3D12_INPUT_ELEMENT_DESC> layout;
    if (mesh) {
        constexpr auto vec3 = DXGI_FORMAT_R32G32B32_FLOAT;
        constexpr auto vec2 = DXGI_FORMAT_R32G32_FLOAT;
        constexpr auto vec4 = DXGI_FORMAT_R32G32B32A32_FLOAT;
        constexpr DXGI_FORMAT formats[]{vec3, vec3, vec3, vec2, vec2, vec4};
        constexpr UINT offsets[]{offsetof(Vertex, position), offsetof(Vertex, normal), offsetof(Vertex, albedo),
                                 offsetof(Vertex, metalRough), offsetof(Vertex, uv), offsetof(Vertex, tangent)};
        for (UINT i = 0; i < 6; ++i)
            if (!shadow || i == 0 || i == 3 || (k.cutout && i == 4))
                layout.push_back({"TEXCOORD", i, formats[i], 0, offsets[i], D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0});
        for (UINT i = 0; i < 4; ++i)
            layout.push_back({"TEXCOORD", i + 6, vec4, 1, i * 16, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1});
        if (k.skinned) {
            layout.push_back({"TEXCOORD", 10, DXGI_FORMAT_R16G16B16A16_UINT, 2, offsetof(SkinVertex, joints),
                              D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0});
            layout.push_back({"TEXCOORD", 11, vec4, 2, offsetof(SkinVertex, weights),
                              D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0});
        }
        p.InputLayout = {layout.data(), UINT(layout.size())};
    }
    p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    p.SampleMask = UINT_MAX;
    p.SampleDesc.Count = 1;
    auto &r = p.RasterizerState;
    r.FillMode = D3D12_FILL_MODE_SOLID;
    r.CullMode = D3D12_CULL_MODE_NONE;
    r.DepthClipEnable = TRUE;
    r.DepthBias = shadow ? 2 : 0;
    r.SlopeScaledDepthBias = shadow ? 2.5f : 0;
    p.DepthStencilState.DepthEnable = mesh;
    p.DepthStencilState.DepthWriteMask = mesh && !k.blend && !k.fringe ? D3D12_DEPTH_WRITE_MASK_ALL
                                                                     : D3D12_DEPTH_WRITE_MASK_ZERO;
    p.DepthStencilState.DepthFunc = k.reverse ? D3D12_COMPARISON_FUNC_GREATER : D3D12_COMPARISON_FUNC_LESS;
    p.DSVFormat = mesh ? depth : DXGI_FORMAT_UNKNOWN;
    p.NumRenderTargets = shadow ? 0 : opaque ? 3 : 1;
    if (opaque) {
        p.RTVFormats[0] = p.RTVFormats[1] = hdr;
        p.RTVFormats[2] = opticalFormat;
    } else if (!shadow) {
        p.RTVFormats[0] = optical(k.pass) ? opticalFormat : display;
    }
    auto &blend = p.BlendState.RenderTarget[0];
    blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    blend.BlendEnable = k.blend || k.overlay || k.fringe;
    blend.SrcBlend = D3D12_BLEND_SRC_ALPHA;
    blend.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
    blend.BlendOp = D3D12_BLEND_OP_ADD;
    blend.SrcBlendAlpha = D3D12_BLEND_ONE;
    blend.DestBlendAlpha = k.fringe ? D3D12_BLEND_ONE : D3D12_BLEND_INV_SRC_ALPHA;
    blend.BlendOpAlpha = k.fringe ? D3D12_BLEND_OP_MAX : D3D12_BLEND_OP_ADD;
    if (opaque) {
        // Transparent glass writes its own surface attributes. Interpolating
        // them with those of an underlying object would corrupt reprojection.
        p.BlendState.IndependentBlendEnable = TRUE;
        p.BlendState.RenderTarget[1] = blend;
        p.BlendState.RenderTarget[2] = blend;
        p.BlendState.RenderTarget[2].BlendEnable = FALSE;
        if (k.weather) p.BlendState.RenderTarget[2].RenderTargetWriteMask = 0;
        if (k.pbr && k.blend) {
            p.BlendState.RenderTarget[1].RenderTargetWriteMask = 0;
            p.BlendState.RenderTarget[2].RenderTargetWriteMask = 0;
        }
    }
    ComPtr<ID3D12PipelineState> state;
    check(device->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(&state)), "graphics pipeline");
    return state;
}
ID3D12PipelineState *Pipelines::get(PipelineKey key) {
    if (stageTwo(key.pass)) key.pass = PassId::HiZ0;
    else if (key.pass >= PassId::Down0 && key.pass <= PassId::Up0) key.pass = PassId::Down0;
    auto &state = cache[key];
    if (!state) state = create(key);
    return state.Get();
}
} // namespace omg::dx
