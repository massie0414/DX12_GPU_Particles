// PostProcess.cpp

#include "PostProcess.h"

#include "ShaderShared.h"

#include "CompiledShaders/FullscreenVS.h"
#include "CompiledShaders/BloomDownsamplePS.h"
#include "CompiledShaders/BloomUpsamplePS.h"
#include "CompiledShaders/CompositePS.h"

#include <algorithm>

namespace
{
enum RootParameter : UINT
{
    kRootConstants = 0,  // b1: PostConstants (ルート定数)
    kRootSource0,        // t0
    kRootSource1,        // t1
    kRootParameterCount
};

constexpr UINT kNumPostConstants = sizeof(shader::PostConstants) / sizeof(uint32_t);
static_assert(sizeof(shader::PostConstants) % sizeof(uint32_t) == 0, "");

// SRV ヒープ内の配置
constexpr UINT kSrvScene  = 0;
constexpr UINT kSrvBloom0 = 1;
constexpr UINT kSrvNull   = kSrvBloom0 + PostProcess::kBloomLevels;
constexpr UINT kSrvCount  = kSrvNull + 1;

constexpr D3D12_RESOURCE_STATES kRenderTarget = D3D12_RESOURCE_STATE_RENDER_TARGET;
constexpr D3D12_RESOURCE_STATES kPixelRead    = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

void CreateTexture2DSrv(ID3D12Device* device, ID3D12Resource* resource, DXGI_FORMAT format,
                        D3D12_CPU_DESCRIPTOR_HANDLE handle)
{
    D3D12_SHADER_RESOURCE_VIEW_DESC desc = {};
    desc.Format                          = format;
    desc.ViewDimension                   = D3D12_SRV_DIMENSION_TEXTURE2D;
    desc.Shader4ComponentMapping         = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    desc.Texture2D.MipLevels             = 1;
    device->CreateShaderResourceView(resource, &desc, handle);
}
} // namespace

void PostProcess::Initialize(ID3D12Device* device, DXGI_FORMAT sceneFormat, DXGI_FORMAT outputFormat)
{
    m_sceneFormat = sceneFormat;

    // ルートシグネチャ: ルート定数 + 入力テクスチャ 2 枚 (それぞれ 1 要素のディスクリプタテーブル) + 静的サンプラー
    D3D12_DESCRIPTOR_RANGE ranges[2] = {};
    for (UINT i = 0; i < 2; ++i)
    {
        ranges[i].RangeType                         = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        ranges[i].NumDescriptors                    = 1;
        ranges[i].BaseShaderRegister                = i;  // t0, t1
        ranges[i].RegisterSpace                     = 0;
        ranges[i].OffsetInDescriptorsFromTableStart = 0;
    }

    D3D12_ROOT_PARAMETER params[kRootParameterCount] = {};
    params[kRootConstants].ParameterType            = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[kRootConstants].Constants.ShaderRegister = 1;  // b1
    params[kRootConstants].Constants.Num32BitValues = kNumPostConstants;
    params[kRootConstants].ShaderVisibility         = D3D12_SHADER_VISIBILITY_PIXEL;
    for (UINT i = 0; i < 2; ++i)
    {
        D3D12_ROOT_PARAMETER& p                = params[kRootSource0 + i];
        p.ParameterType                       = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p.DescriptorTable.NumDescriptorRanges = 1;
        p.DescriptorTable.pDescriptorRanges   = &ranges[i];
        p.ShaderVisibility                    = D3D12_SHADER_VISIBILITY_PIXEL;
    }

    D3D12_STATIC_SAMPLER_DESC sampler = {};
    sampler.Filter                    = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU                  = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.AddressV                  = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.AddressW                  = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.MaxAnisotropy             = 1;
    sampler.ComparisonFunc            = D3D12_COMPARISON_FUNC_NEVER;
    sampler.BorderColor               = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
    sampler.MinLOD                    = 0.0f;
    sampler.MaxLOD                    = D3D12_FLOAT32_MAX;
    sampler.ShaderRegister            = 0;  // s0
    sampler.ShaderVisibility          = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_ROOT_SIGNATURE_DESC desc = {};
    desc.NumParameters             = kRootParameterCount;
    desc.pParameters               = params;
    desc.NumStaticSamplers         = 1;
    desc.pStaticSamplers           = &sampler;
    desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_DENY_VERTEX_SHADER_ROOT_ACCESS |
                 D3D12_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS |
                 D3D12_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS |
                 D3D12_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS;
    m_rootSignature = dx::CreateRootSignature(device, desc, L"PostProcessRootSignature");

    // PSO
    const D3D12_SHADER_BYTECODE vs = dx::Bytecode(g_FullscreenVS);
    {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pso = dx::DefaultGraphicsPipelineDesc(
            m_rootSignature.Get(), vs, dx::Bytecode(g_BloomDownsamplePS), kBloomFormat);
        THROW_IF_FAILED(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&m_downsamplePso)));
        m_downsamplePso->SetName(L"BloomDownsamplePSO");
    }
    {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pso = dx::DefaultGraphicsPipelineDesc(
            m_rootSignature.Get(), vs, dx::Bytecode(g_BloomUpsamplePS), kBloomFormat);
        pso.BlendState = dx::BlendAdditive();   // 1 段大きい段に足し込む
        THROW_IF_FAILED(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&m_upsamplePso)));
        m_upsamplePso->SetName(L"BloomUpsamplePSO");
    }
    {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pso = dx::DefaultGraphicsPipelineDesc(
            m_rootSignature.Get(), vs, dx::Bytecode(g_CompositePS), outputFormat);
        THROW_IF_FAILED(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&m_compositePso)));
        m_compositePso->SetName(L"CompositePSO");
    }

    m_srvHeap.Create(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kSrvCount, true, L"PostProcessSrvHeap");
    m_rtvHeap.Create(device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, kBloomLevels, false, L"PostProcessRtvHeap");

    // 使わないスロット用の null SRV
    CreateTexture2DSrv(device, nullptr, DXGI_FORMAT_R8G8B8A8_UNORM, m_srvHeap.Cpu(kSrvNull));
}

void PostProcess::Resize(ID3D12Device* device, ID3D12Resource* scene, UINT width, UINT height)
{
    m_width  = width;
    m_height = height;

    CreateTexture2DSrv(device, scene, m_sceneFormat, m_srvHeap.Cpu(kSrvScene));

    for (UINT i = 0; i < kBloomLevels; ++i)
    {
        BloomLevel& level = m_levels[i];
        level.width       = std::max(1u, width >> (i + 1));
        level.height      = std::max(1u, height >> (i + 1));

        // 縮小パスで全画素を上書きするのでクリアは不要 (最適化クリア値も指定しない)
        wchar_t name[32];
        swprintf_s(name, L"Bloom%u", i);
        level.texture.resource = dx::CreateTexture2D(device, level.width, level.height, kBloomFormat,
                                                     D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, kPixelRead, nullptr,
                                                     name);
        level.texture.state = kPixelRead;

        device->CreateRenderTargetView(level.texture.Get(), nullptr, m_rtvHeap.Cpu(i));
        CreateTexture2DSrv(device, level.texture.Get(), kBloomFormat, m_srvHeap.Cpu(kSrvBloom0 + i));
    }
}

void PostProcess::DrawFullscreen(ID3D12GraphicsCommandList* commandList, D3D12_CPU_DESCRIPTOR_HANDLE rtv,
                                 UINT width, UINT height)
{
    const D3D12_VIEWPORT viewport = { 0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f };
    const D3D12_RECT     scissor  = { 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) };
    commandList->RSSetViewports(1, &viewport);
    commandList->RSSetScissorRects(1, &scissor);
    commandList->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    commandList->DrawInstanced(3, 1, 0, 0);   // 画面を覆う三角形 1 枚
}

void PostProcess::Render(ID3D12GraphicsCommandList* commandList, dx::TrackedResource& scene,
                         D3D12_CPU_DESCRIPTOR_HANDLE outputRtv, const PostProcessSettings& settings)
{
    ID3D12DescriptorHeap* heaps[] = { m_srvHeap.Heap() };
    commandList->SetDescriptorHeaps(1, heaps);
    commandList->SetGraphicsRootSignature(m_rootSignature.Get());
    commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    dx::BarrierBatch barriers;
    barriers.Transition(scene, kPixelRead);
    barriers.Flush(commandList);

    shader::PostConstants constants = {};
    constants.upsampleRadius        = settings.bloomRadius;
    constants.bloomStrength         = settings.bloomEnabled ? settings.bloomStrength : 0.0f;
    constants.exposure              = settings.exposure;
    constants.vignette              = settings.vignette;

    if (settings.bloomEnabled)
    {
        // 1) 縮小: シーン → Bloom0 → Bloom1 → ...
        commandList->SetPipelineState(m_downsamplePso.Get());
        UINT sourceWidth  = m_width;
        UINT sourceHeight = m_height;
        for (UINT i = 0; i < kBloomLevels; ++i)
        {
            BloomLevel& target = m_levels[i];
            barriers.Transition(target.texture, kRenderTarget);
            if (i > 0)
            {
                barriers.Transition(m_levels[i - 1].texture, kPixelRead);
            }
            barriers.Flush(commandList);

            constants.sourceTexelSize = { 1.0f / sourceWidth, 1.0f / sourceHeight };
            commandList->SetGraphicsRoot32BitConstants(kRootConstants, kNumPostConstants, &constants, 0);
            commandList->SetGraphicsRootDescriptorTable(kRootSource0,
                                                        m_srvHeap.Gpu(i == 0 ? kSrvScene : kSrvBloom0 + i - 1));
            commandList->SetGraphicsRootDescriptorTable(kRootSource1, m_srvHeap.Gpu(kSrvNull));
            DrawFullscreen(commandList, m_rtvHeap.Cpu(i), target.width, target.height);

            sourceWidth  = target.width;
            sourceHeight = target.height;
        }

        // 2) 拡大: 小さい段から順に、1 段大きい段へ加算していく
        commandList->SetPipelineState(m_upsamplePso.Get());
        for (int i = static_cast<int>(kBloomLevels) - 2; i >= 0; --i)
        {
            BloomLevel& target = m_levels[i];
            BloomLevel& source = m_levels[i + 1];
            barriers.Transition(source.texture, kPixelRead);
            barriers.Transition(target.texture, kRenderTarget);
            barriers.Flush(commandList);

            constants.sourceTexelSize = { 1.0f / source.width, 1.0f / source.height };
            commandList->SetGraphicsRoot32BitConstants(kRootConstants, kNumPostConstants, &constants, 0);
            commandList->SetGraphicsRootDescriptorTable(kRootSource0, m_srvHeap.Gpu(kSrvBloom0 + i + 1));
            commandList->SetGraphicsRootDescriptorTable(kRootSource1, m_srvHeap.Gpu(kSrvNull));
            DrawFullscreen(commandList, m_rtvHeap.Cpu(static_cast<UINT>(i)), target.width, target.height);
        }

        barriers.Transition(m_levels[0].texture, kPixelRead);
        barriers.Flush(commandList);
    }

    // 3) 合成 + トーンマップ → バックバッファ
    commandList->SetPipelineState(m_compositePso.Get());
    constants.sourceTexelSize = { 1.0f / m_width, 1.0f / m_height };
    commandList->SetGraphicsRoot32BitConstants(kRootConstants, kNumPostConstants, &constants, 0);
    commandList->SetGraphicsRootDescriptorTable(kRootSource0, m_srvHeap.Gpu(kSrvScene));
    commandList->SetGraphicsRootDescriptorTable(kRootSource1,
                                                m_srvHeap.Gpu(settings.bloomEnabled ? kSrvBloom0 : kSrvNull));
    DrawFullscreen(commandList, outputRtv, m_width, m_height);
}
