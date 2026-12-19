// GpuParticleSystem.cpp

#include "GpuParticleSystem.h"

// fxc がビルド時に生成するシェーダーバイトコード (const BYTE g_Xxx[])
#include "CompiledShaders/ParticleResetCS.h"
#include "CompiledShaders/ParticleKickoffCS.h"
#include "CompiledShaders/ParticleEmitCS.h"
#include "CompiledShaders/ParticleSimulateCS.h"
#include "CompiledShaders/ParticleFinishCS.h"
#include "CompiledShaders/ParticleVS.h"
#include "CompiledShaders/ParticlePS.h"

using shader::Particle;

static_assert(sizeof(Particle) == 48, "Particle のレイアウトが HLSL 側と一致しません");
static_assert(shader::kArgsEmitDispatch + sizeof(D3D12_DISPATCH_ARGUMENTS) <= shader::kArgsSimulateDispatch, "");
static_assert(shader::kArgsSimulateDispatch + sizeof(D3D12_DISPATCH_ARGUMENTS) <= shader::kArgsDraw, "");
static_assert(shader::kArgsDraw + sizeof(D3D12_DRAW_ARGUMENTS) <= shader::kArgsBufferSize, "");

namespace
{
// コンピュート用ルートシグネチャ。すべてルートディスクリプタなので、ディスクリプタヒープは不要。
// (生存リストの入れ替えも、バインドする GPU アドレスを入れ替えるだけで済む)
enum ComputeRootParameter : UINT
{
    kComputeRootFrameConstants = 0,  // b0
    kComputeRootParticles,           // u0
    kComputeRootDeadList,            // u1
    kComputeRootAliveListCurrent,    // u2
    kComputeRootAliveListNext,       // u3
    kComputeRootCounters,            // u4
    kComputeRootIndirectArgs,        // u5
    kComputeRootParameterCount
};

// 描画用ルートシグネチャ
enum RenderRootParameter : UINT
{
    kRenderRootFrameConstants = 0,  // b0
    kRenderRootParticles,           // t0
    kRenderRootAliveList,           // t1
    kRenderRootParameterCount
};

constexpr D3D12_RESOURCE_STATES kUav           = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
constexpr D3D12_RESOURCE_STATES kIndirect      = D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT;
constexpr D3D12_RESOURCE_STATES kShaderRead    = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr D3D12_RESOURCE_STATES kCopySource    = D3D12_RESOURCE_STATE_COPY_SOURCE;
constexpr D3D12_RESOURCE_STATES kCommon        = D3D12_RESOURCE_STATE_COMMON;

ComPtr<ID3D12CommandSignature> CreateCommandSignature(ID3D12Device* device, D3D12_INDIRECT_ARGUMENT_TYPE type,
                                                      UINT byteStride, const wchar_t* name)
{
    D3D12_INDIRECT_ARGUMENT_DESC argument = {};
    argument.Type                         = type;

    D3D12_COMMAND_SIGNATURE_DESC desc = {};
    desc.ByteStride                   = byteStride;
    desc.NumArgumentDescs             = 1;
    desc.pArgumentDescs               = &argument;

    // ルート引数を変更しないので、ルートシグネチャは nullptr でよい
    ComPtr<ID3D12CommandSignature> signature;
    THROW_IF_FAILED(device->CreateCommandSignature(&desc, nullptr, IID_PPV_ARGS(&signature)));
    signature->SetName(name);
    return signature;
}
} // namespace

void GpuParticleSystem::Initialize(ID3D12Device* device, uint32_t maxParticles, DXGI_FORMAT colorFormat,
                                   DXGI_FORMAT depthFormat)
{
    m_maxParticles = maxParticles;

    // -----------------------------------------------------------------------
    // GPU バッファ (すべて DEFAULT ヒープ・UAV 可。COMMON ステートで作られる)
    // -----------------------------------------------------------------------
    const D3D12_RESOURCE_FLAGS uavFlag = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    const UINT64 count = maxParticles;

    m_particles.resource     = dx::CreateBuffer(device, count * sizeof(Particle), D3D12_HEAP_TYPE_DEFAULT, uavFlag, L"Particles");
    m_deadList.resource      = dx::CreateBuffer(device, count * sizeof(uint32_t), D3D12_HEAP_TYPE_DEFAULT, uavFlag, L"ParticleDeadList");
    m_aliveLists[0].resource = dx::CreateBuffer(device, count * sizeof(uint32_t), D3D12_HEAP_TYPE_DEFAULT, uavFlag, L"ParticleAliveList0");
    m_aliveLists[1].resource = dx::CreateBuffer(device, count * sizeof(uint32_t), D3D12_HEAP_TYPE_DEFAULT, uavFlag, L"ParticleAliveList1");
    m_counters.resource      = dx::CreateBuffer(device, shader::kCounterBufferSize, D3D12_HEAP_TYPE_DEFAULT, uavFlag, L"ParticleCounters");
    m_indirectArgs.resource  = dx::CreateBuffer(device, shader::kArgsBufferSize, D3D12_HEAP_TYPE_DEFAULT, uavFlag, L"ParticleIndirectArgs");

    // -----------------------------------------------------------------------
    // コンピュート用ルートシグネチャと PSO
    // -----------------------------------------------------------------------
    {
        D3D12_ROOT_PARAMETER params[kComputeRootParameterCount] = {};
        params[kComputeRootFrameConstants].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[kComputeRootFrameConstants].Descriptor.ShaderRegister = 0;
        params[kComputeRootFrameConstants].ShaderVisibility          = D3D12_SHADER_VISIBILITY_ALL;
        for (UINT i = 0; i < 6; ++i)
        {
            D3D12_ROOT_PARAMETER& p    = params[kComputeRootParticles + i];
            p.ParameterType            = D3D12_ROOT_PARAMETER_TYPE_UAV;
            p.Descriptor.ShaderRegister = i;  // u0 .. u5
            p.ShaderVisibility         = D3D12_SHADER_VISIBILITY_ALL;
        }

        D3D12_ROOT_SIGNATURE_DESC desc = {};
        desc.NumParameters             = kComputeRootParameterCount;
        desc.pParameters               = params;
        m_computeRootSignature = dx::CreateRootSignature(device, desc, L"ParticleComputeRootSignature");

        ID3D12RootSignature* rs = m_computeRootSignature.Get();
        m_resetPso    = dx::CreateComputePipeline(device, rs, dx::Bytecode(g_ParticleResetCS), L"ParticleResetCS");
        m_kickoffPso  = dx::CreateComputePipeline(device, rs, dx::Bytecode(g_ParticleKickoffCS), L"ParticleKickoffCS");
        m_emitPso     = dx::CreateComputePipeline(device, rs, dx::Bytecode(g_ParticleEmitCS), L"ParticleEmitCS");
        m_simulatePso = dx::CreateComputePipeline(device, rs, dx::Bytecode(g_ParticleSimulateCS), L"ParticleSimulateCS");
        m_finishPso   = dx::CreateComputePipeline(device, rs, dx::Bytecode(g_ParticleFinishCS), L"ParticleFinishCS");
    }

    // -----------------------------------------------------------------------
    // ExecuteIndirect 用のコマンドシグネチャ
    // -----------------------------------------------------------------------
    m_dispatchSignature = CreateCommandSignature(device, D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH,
                                                 sizeof(D3D12_DISPATCH_ARGUMENTS), L"ParticleDispatchSignature");
    m_drawSignature     = CreateCommandSignature(device, D3D12_INDIRECT_ARGUMENT_TYPE_DRAW,
                                                 sizeof(D3D12_DRAW_ARGUMENTS), L"ParticleDrawSignature");

    // -----------------------------------------------------------------------
    // 描画用ルートシグネチャと PSO
    // -----------------------------------------------------------------------
    {
        D3D12_ROOT_PARAMETER params[kRenderRootParameterCount] = {};
        params[kRenderRootFrameConstants].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[kRenderRootFrameConstants].Descriptor.ShaderRegister = 0;
        params[kRenderRootFrameConstants].ShaderVisibility          = D3D12_SHADER_VISIBILITY_ALL;
        params[kRenderRootParticles].ParameterType                  = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[kRenderRootParticles].Descriptor.ShaderRegister      = 0;  // t0
        params[kRenderRootParticles].ShaderVisibility               = D3D12_SHADER_VISIBILITY_VERTEX;
        params[kRenderRootAliveList].ParameterType                  = D3D12_ROOT_PARAMETER_TYPE_SRV;
        params[kRenderRootAliveList].Descriptor.ShaderRegister      = 1;  // t1
        params[kRenderRootAliveList].ShaderVisibility               = D3D12_SHADER_VISIBILITY_VERTEX;

        D3D12_ROOT_SIGNATURE_DESC desc = {};
        desc.NumParameters             = kRenderRootParameterCount;
        desc.pParameters               = params;
        desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS |
                     D3D12_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS |
                     D3D12_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS;
        m_renderRootSignature = dx::CreateRootSignature(device, desc, L"ParticleRenderRootSignature");

        D3D12_GRAPHICS_PIPELINE_STATE_DESC pso = dx::DefaultGraphicsPipelineDesc(
            m_renderRootSignature.Get(), dx::Bytecode(g_ParticleVS), dx::Bytecode(g_ParticlePS), colorFormat);
        pso.BlendState        = dx::BlendAdditive();   // 光の加算合成
        pso.DepthStencilState = dx::DepthReadOnly();   // 床で隠れる部分は描かないが、深度は書かない
        pso.DSVFormat         = depthFormat;
        THROW_IF_FAILED(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&m_renderPso)));
        m_renderPso->SetName(L"ParticleRenderPSO");
    }
}

void GpuParticleSystem::SetComputeRoot(ID3D12GraphicsCommandList* commandList, D3D12_GPU_VIRTUAL_ADDRESS frameConstants)
{
    const dx::TrackedResource& current = m_aliveLists[m_currentAliveList];
    const dx::TrackedResource& next    = m_aliveLists[m_currentAliveList ^ 1];

    commandList->SetComputeRootSignature(m_computeRootSignature.Get());
    commandList->SetComputeRootConstantBufferView(kComputeRootFrameConstants, frameConstants);
    commandList->SetComputeRootUnorderedAccessView(kComputeRootParticles, m_particles.GpuAddress());
    commandList->SetComputeRootUnorderedAccessView(kComputeRootDeadList, m_deadList.GpuAddress());
    commandList->SetComputeRootUnorderedAccessView(kComputeRootAliveListCurrent, current.GpuAddress());
    commandList->SetComputeRootUnorderedAccessView(kComputeRootAliveListNext, next.GpuAddress());
    commandList->SetComputeRootUnorderedAccessView(kComputeRootCounters, m_counters.GpuAddress());
    commandList->SetComputeRootUnorderedAccessView(kComputeRootIndirectArgs, m_indirectArgs.GpuAddress());
}

void GpuParticleSystem::Reset(ID3D12GraphicsCommandList* commandList, D3D12_GPU_VIRTUAL_ADDRESS frameConstants)
{
    dx::BarrierBatch barriers;
    barriers.Transition(m_particles, kUav);
    barriers.Transition(m_deadList, kUav);
    barriers.Transition(m_aliveLists[0], kUav);
    barriers.Transition(m_aliveLists[1], kUav);
    barriers.Transition(m_counters, kUav);
    barriers.Transition(m_indirectArgs, kUav);
    barriers.Flush(commandList);

    m_currentAliveList = 0;
    SetComputeRoot(commandList, frameConstants);
    commandList->SetPipelineState(m_resetPso.Get());
    commandList->Dispatch((m_maxParticles + PARTICLE_GROUP_SIZE - 1) / PARTICLE_GROUP_SIZE, 1, 1);

    // 続くパスがリセット結果を読めるよう、UAV への書き込み完了を待つ
    barriers.Uav();
    barriers.Flush(commandList);
}

void GpuParticleSystem::Update(ID3D12GraphicsCommandList* commandList, D3D12_GPU_VIRTUAL_ADDRESS frameConstants)
{
    dx::TrackedResource& current = m_aliveLists[m_currentAliveList];      // 入力: 前フレームの生存リスト
    dx::TrackedResource& next    = m_aliveLists[m_currentAliveList ^ 1];  // 出力: 今フレームの生存リスト

    dx::BarrierBatch barriers;
    barriers.Transition(m_particles, kUav);
    barriers.Transition(m_deadList, kUav);
    barriers.Transition(current, kUav);
    barriers.Transition(next, kUav);
    barriers.Transition(m_counters, kUav);
    barriers.Transition(m_indirectArgs, kUav);
    barriers.Flush(commandList);

    SetComputeRoot(commandList, frameConstants);

    // 1) Kickoff: 発生数を決め、Emit / Simulate の Dispatch 引数を GPU 上で書く
    commandList->SetPipelineState(m_kickoffPso.Get());
    commandList->Dispatch(1, 1, 1);

    barriers.Uav();                                   // カウンタの書き込みを後続パスへ見せる
    barriers.Transition(m_indirectArgs, kIndirect);   // 間接引数として読めるようにする
    barriers.Flush(commandList);

    // 2) Emit: 新しい火花を発生させる (スレッドグループ数は GPU が決めた値)
    commandList->SetPipelineState(m_emitPso.Get());
    commandList->ExecuteIndirect(m_dispatchSignature.Get(), 1, m_indirectArgs.Get(), shader::kArgsEmitDispatch,
                                 nullptr, 0);

    barriers.Uav();
    barriers.Flush(commandList);

    // 3) Simulate: 全生存パーティクルを並列に更新し、生存リストを詰め直す
    commandList->SetPipelineState(m_simulatePso.Get());
    commandList->ExecuteIndirect(m_dispatchSignature.Get(), 1, m_indirectArgs.Get(), shader::kArgsSimulateDispatch,
                                 nullptr, 0);

    barriers.Uav();
    barriers.Transition(m_indirectArgs, kUav);        // Finish が描画引数を書き込むため UAV に戻す
    barriers.Flush(commandList);

    // 4) Finish: 生存数を描画の間接引数へ
    commandList->SetPipelineState(m_finishPso.Get());
    commandList->Dispatch(1, 1, 1);

    barriers.Uav();
    barriers.Flush(commandList);

    // 今回の出力リストが「最新」になり、次フレームの入力になる
    m_currentAliveList ^= 1;
}

void GpuParticleSystem::Render(ID3D12GraphicsCommandList* commandList, D3D12_GPU_VIRTUAL_ADDRESS frameConstants)
{
    dx::TrackedResource& aliveList = m_aliveLists[m_currentAliveList];

    // コンピュートで書いたバッファを、頂点シェーダーの入力 / 間接引数として読めるステートへ
    dx::BarrierBatch barriers;
    barriers.Transition(m_particles, kShaderRead);
    barriers.Transition(aliveList, kShaderRead);
    barriers.Transition(m_indirectArgs, kIndirect);
    barriers.Flush(commandList);

    commandList->SetGraphicsRootSignature(m_renderRootSignature.Get());
    commandList->SetPipelineState(m_renderPso.Get());
    commandList->SetGraphicsRootConstantBufferView(kRenderRootFrameConstants, frameConstants);
    commandList->SetGraphicsRootShaderResourceView(kRenderRootParticles, m_particles.GpuAddress());
    commandList->SetGraphicsRootShaderResourceView(kRenderRootAliveList, aliveList.GpuAddress());
    commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);

    // DrawInstanced(4, 生存数, 0, 0) 相当。インスタンス数は GPU 上の値がそのまま使われる
    commandList->ExecuteIndirect(m_drawSignature.Get(), 1, m_indirectArgs.Get(), shader::kArgsDraw, nullptr, 0);
}

void GpuParticleSystem::CopyCounters(ID3D12GraphicsCommandList* commandList, ID3D12Resource* readbackBuffer,
                                     UINT64 offset)
{
    dx::BarrierBatch barriers;
    barriers.Transition(m_counters, kCopySource);
    barriers.Flush(commandList);

    commandList->CopyBufferRegion(readbackBuffer, offset, m_counters.Get(), 0, shader::kCounterBufferSize);
}

void GpuParticleSystem::EndFrame(ID3D12GraphicsCommandList* commandList)
{
    dx::BarrierBatch barriers;
    barriers.Transition(m_particles, kCommon);
    barriers.Transition(m_deadList, kCommon);
    barriers.Transition(m_aliveLists[0], kCommon);
    barriers.Transition(m_aliveLists[1], kCommon);
    barriers.Transition(m_counters, kCommon);
    barriers.Transition(m_indirectArgs, kCommon);
    barriers.Flush(commandList);
}
