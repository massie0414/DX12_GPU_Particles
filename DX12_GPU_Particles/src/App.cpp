// App.cpp

#include "App.h"

#include "CompiledShaders/FloorVS.h"
#include "CompiledShaders/FloorPS.h"

#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace DirectX;

namespace
{
constexpr DXGI_FORMAT kBackBufferFormat    = DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr DXGI_FORMAT kBackBufferRtvFormat = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;  // sRGB のビューで書き込む
constexpr DXGI_FORMAT kHdrFormat           = DXGI_FORMAT_R16G16B16A16_FLOAT;   // 加算合成しても飽和しない HDR
constexpr DXGI_FORMAT kDepthFormat         = DXGI_FORMAT_D32_FLOAT;

constexpr D3D12_RESOURCE_STATES kRenderTarget = D3D12_RESOURCE_STATE_RENDER_TARGET;

// 連続放出の量 (個/秒)。↑↓キーで切り替える
constexpr uint32_t kEmitRates[] = { 0,      2000,   5000,   10000,  20000,   40000,
                                    80000,  150000, 300000, 600000, 1000000, 2000000 };
constexpr int      kEmitRateCount        = static_cast<int>(sizeof(kEmitRates) / sizeof(kEmitRates[0]));
constexpr int      kDefaultEmitRateIndex = 5;   // 40,000 個/秒

constexpr uint32_t kBurstCount = 60000;   // 1 回のバースト (爆発) で発生させる数

// 火花の物理パラメータ
constexpr float kGravity      = 9.8f;     // 重力加速度 [m/s^2]
constexpr float kDrag         = 0.35f;    // 空気抵抗 [1/s]
constexpr float kBounce       = 0.35f;    // 床の反発係数
constexpr float kFriction     = 0.65f;    // 床に当たったときの水平速度の減衰
constexpr float kStreakLength = 0.035f;   // 尾の長さ = 速度 × この秒数
constexpr float kFloorHeight  = 0.0f;

// カメラ
constexpr float kFieldOfViewY = XMConvertToRadians(50.0f);
constexpr float kNearZ        = 0.05f;
constexpr float kFarZ         = 200.0f;

uint32_t XorShift32(uint32_t& state)
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

float RandomRange(uint32_t& state, float low, float high)
{
    const float unit = static_cast<float>(XorShift32(state) >> 8) * (1.0f / 16777216.0f);
    return low + (high - low) * unit;
}

std::wstring FormatWithCommas(uint64_t value)
{
    const std::wstring digits = std::to_wstring(value);
    std::wstring       result;
    const size_t       length = digits.size();
    for (size_t i = 0; i < length; ++i)
    {
        result += digits[i];
        const size_t remaining = length - i - 1;
        if (remaining > 0 && remaining % 3 == 0)
        {
            result += L',';
        }
    }
    return result;
}

std::string FormatWithCommasUtf8(uint64_t value)
{
    return WideToUtf8(FormatWithCommas(value));
}
} // namespace

// ===========================================================================
// 初期化 / 終了
// ===========================================================================
App::App(const AppOptions& options)
    : m_options(options)
    , m_emitRateIndex(kDefaultEmitRateIndex)
    , m_vsync(options.vsync)
{
    QueryPerformanceFrequency(&m_qpcFrequency);
}

App::~App()
{
    try
    {
        WaitForGpu();
    }
    catch (...)
    {
    }
    if (m_fenceEvent != nullptr)
    {
        CloseHandle(m_fenceEvent);
    }
}

void App::Initialize(HWND hwnd)
{
    m_hwnd = hwnd;

    RECT client = {};
    GetClientRect(hwnd, &client);
    m_width  = static_cast<UINT>(std::max<LONG>(1, client.right - client.left));
    m_height = static_cast<UINT>(std::max<LONG>(1, client.bottom - client.top));

    CreateDevice();
    CreateCommandObjects();
    CreateSwapChain();
    CreateFrameResources();
    CreateFloorPipeline();

    m_particles.Initialize(m_device.Get(), m_options.maxParticles, kHdrFormat, kDepthFormat);
    m_postProcess.Initialize(m_device.Get(), kHdrFormat, kBackBufferRtvFormat);

    CreateSizeDependentResources();

    // 最初のフレームで「前フレームのエミッター位置」が不定にならないよう、ここで一度計算しておく
    UpdateScene(0.0f);

    LogPrint("Max particles: %s (%s MB)", FormatWithCommasUtf8(m_options.maxParticles).c_str(),
             FormatWithCommasUtf8((uint64_t(m_options.maxParticles) * (sizeof(shader::Particle) + 12)) >> 20).c_str());
    QueryPerformanceCounter(&m_qpcLast);
}

void App::CreateDevice()
{
    bool enableDebugLayer = m_options.debugLayer || m_options.gpuValidation;
#ifdef _DEBUG
    enableDebugLayer = true;
#endif

    UINT factoryFlags = 0;
    if (enableDebugLayer)
    {
        ComPtr<ID3D12Debug> debug;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))
        {
            debug->EnableDebugLayer();
            factoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
            if (m_options.gpuValidation)
            {
                ComPtr<ID3D12Debug1> debug1;
                if (SUCCEEDED(debug.As(&debug1)))
                {
                    debug1->SetEnableGPUBasedValidation(TRUE);
                }
            }
            LogPrint("D3D12 debug layer: enabled%s", m_options.gpuValidation ? " (+ GPU-based validation)" : "");
        }
        else
        {
            enableDebugLayer = false;
            LogPrint("D3D12 debug layer: not available (Windows の「グラフィックス ツール」をインストールしてください)");
        }
    }

    HRESULT hr = CreateDXGIFactory2(factoryFlags, IID_PPV_ARGS(&m_factory));
    if (FAILED(hr) && factoryFlags != 0)
    {
        hr = CreateDXGIFactory2(0, IID_PPV_ARGS(&m_factory));
    }
    THROW_IF_FAILED(hr);

    if (m_options.useWarp)
    {
        THROW_IF_FAILED(m_factory->EnumWarpAdapter(IID_PPV_ARGS(&m_adapter)));
        THROW_IF_FAILED(D3D12CreateDevice(m_adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device)));
    }
    else
    {
        // 高性能 GPU を優先して、D3D12 デバイスを作れる最初のアダプターを使う
        for (UINT i = 0;; ++i)
        {
            ComPtr<IDXGIAdapter1> adapter;
            if (m_factory->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                                                      IID_PPV_ARGS(&adapter)) == DXGI_ERROR_NOT_FOUND)
            {
                break;
            }
            DXGI_ADAPTER_DESC1 desc = {};
            adapter->GetDesc1(&desc);
            if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
            {
                continue;
            }
            if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device))))
            {
                m_adapter = adapter;
                break;
            }
        }
        if (!m_device)
        {
            throw std::runtime_error("Direct3D 12 に対応した GPU が見つかりませんでした。--warp オプションで "
                                     "ソフトウェアレンダリングを試せます。");
        }
    }
    m_device->SetName(L"Device");

    DXGI_ADAPTER_DESC1 adapterDesc = {};
    m_adapter->GetDesc1(&adapterDesc);
    LogPrint("Adapter: %s (VRAM %llu MB)", WideToUtf8(adapterDesc.Description).c_str(),
             static_cast<unsigned long long>(adapterDesc.DedicatedVideoMemory >> 20));

    // デバッグレイヤーのメッセージを取り出せるようにする (INFO は量が多いので除外)
    if (enableDebugLayer && SUCCEEDED(m_device.As(&m_infoQueue)))
    {
        D3D12_MESSAGE_SEVERITY denySeverities[] = { D3D12_MESSAGE_SEVERITY_INFO };
        D3D12_INFO_QUEUE_FILTER filter          = {};
        filter.DenyList.NumSeverities           = 1;
        filter.DenyList.pSeverityList           = denySeverities;
        m_infoQueue->PushStorageFilter(&filter);
        if (IsDebuggerPresent())
        {
            m_infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, TRUE);
            m_infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, TRUE);
        }
    }

    // ティアリング (垂直同期なしの表示) に対応しているか
    BOOL allowTearing = FALSE;
    if (SUCCEEDED(m_factory->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allowTearing,
                                                 sizeof(allowTearing))))
    {
        m_tearingSupported = allowTearing != FALSE;
    }
}

void App::CreateCommandObjects()
{
    D3D12_COMMAND_QUEUE_DESC queueDesc = {};
    queueDesc.Type                     = D3D12_COMMAND_LIST_TYPE_DIRECT;
    THROW_IF_FAILED(m_device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&m_queue)));
    m_queue->SetName(L"DirectQueue");

    for (UINT i = 0; i < kFramesInFlight; ++i)
    {
        THROW_IF_FAILED(m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                         IID_PPV_ARGS(&m_frames[i].allocator)));
    }
    THROW_IF_FAILED(m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_frames[0].allocator.Get(),
                                                nullptr, IID_PPV_ARGS(&m_commandList)));
    THROW_IF_FAILED(m_commandList->Close());

    THROW_IF_FAILED(m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)));
    m_fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (m_fenceEvent == nullptr)
    {
        THROW_IF_FAILED(HRESULT_FROM_WIN32(GetLastError()));
    }

    // GPU 時間計測用のタイムスタンプ
    if (FAILED(m_queue->GetTimestampFrequency(&m_timestampFrequency)) || m_timestampFrequency == 0)
    {
        m_timestampFrequency = 1;
    }
    D3D12_QUERY_HEAP_DESC queryDesc = {};
    queryDesc.Type                  = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    queryDesc.Count                 = kFramesInFlight * kTimestampsPerFrame;
    THROW_IF_FAILED(m_device->CreateQueryHeap(&queryDesc, IID_PPV_ARGS(&m_queryHeap)));

    m_timestampReadback = dx::CreateBuffer(m_device.Get(), sizeof(UINT64) * kFramesInFlight * kTimestampsPerFrame,
                                           D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, L"TimestampReadback");
    m_counterReadback   = dx::CreateBuffer(m_device.Get(), shader::kCounterBufferSize * kFramesInFlight,
                                           D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, L"CounterReadback");
}

void App::CreateSwapChain()
{
    DXGI_SWAP_CHAIN_DESC1 desc = {};
    desc.Width                 = m_width;
    desc.Height                = m_height;
    desc.Format                = kBackBufferFormat;
    desc.SampleDesc.Count      = 1;
    desc.BufferUsage           = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount           = kBackBufferCount;
    desc.Scaling               = DXGI_SCALING_STRETCH;
    desc.SwapEffect            = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.AlphaMode             = DXGI_ALPHA_MODE_IGNORE;
    desc.Flags                 = m_tearingSupported ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;

    ComPtr<IDXGISwapChain1> swapChain;
    THROW_IF_FAILED(m_factory->CreateSwapChainForHwnd(m_queue.Get(), m_hwnd, &desc, nullptr, nullptr, &swapChain));
    // Alt+Enter の排他フルスクリーンは使わない (ボーダーレスのフルスクリーンを自前で行う)
    THROW_IF_FAILED(m_factory->MakeWindowAssociation(m_hwnd, DXGI_MWA_NO_ALT_ENTER));
    THROW_IF_FAILED(swapChain.As(&m_swapChain));

    m_rtvHeap.Create(m_device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV, kBackBufferCount + 1, false, L"RtvHeap");
    m_dsvHeap.Create(m_device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1, false, L"DsvHeap");
}

void App::CreateFrameResources()
{
    const UINT64 constantBufferSize = dx::AlignUp(sizeof(shader::FrameConstants),
                                                  D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT);
    for (UINT i = 0; i < kFramesInFlight; ++i)
    {
        FrameResources& frame = m_frames[i];
        frame.constantBuffer  = dx::CreateBuffer(m_device.Get(), constantBufferSize, D3D12_HEAP_TYPE_UPLOAD,
                                                 D3D12_RESOURCE_FLAG_NONE, L"FrameConstants");
        const D3D12_RANGE noRead = { 0, 0 };
        THROW_IF_FAILED(frame.constantBuffer->Map(0, &noRead, &frame.constantsMapped));
    }
}

void App::CreateFloorPipeline()
{
    D3D12_ROOT_PARAMETER param      = {};
    param.ParameterType             = D3D12_ROOT_PARAMETER_TYPE_CBV;
    param.Descriptor.ShaderRegister = 0;
    param.ShaderVisibility          = D3D12_SHADER_VISIBILITY_ALL;

    D3D12_ROOT_SIGNATURE_DESC desc = {};
    desc.NumParameters             = 1;
    desc.pParameters               = &param;
    m_floorRootSignature = dx::CreateRootSignature(m_device.Get(), desc, L"FloorRootSignature");

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso = dx::DefaultGraphicsPipelineDesc(
        m_floorRootSignature.Get(), dx::Bytecode(g_FloorVS), dx::Bytecode(g_FloorPS), kHdrFormat);
    pso.DepthStencilState = dx::DepthReadWrite();
    pso.DSVFormat         = kDepthFormat;
    THROW_IF_FAILED(m_device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&m_floorPso)));
    m_floorPso->SetName(L"FloorPSO");
}

void App::CreateSizeDependentResources()
{
    // バックバッファ (UNORM のリソースに sRGB のビューを作る)
    for (UINT i = 0; i < kBackBufferCount; ++i)
    {
        THROW_IF_FAILED(m_swapChain->GetBuffer(i, IID_PPV_ARGS(&m_backBuffers[i])));
        wchar_t name[32];
        swprintf_s(name, L"BackBuffer%u", i);
        m_backBuffers[i]->SetName(name);

        D3D12_RENDER_TARGET_VIEW_DESC rtvDesc = {};
        rtvDesc.Format                        = kBackBufferRtvFormat;
        rtvDesc.ViewDimension                 = D3D12_RTV_DIMENSION_TEXTURE2D;
        m_device->CreateRenderTargetView(m_backBuffers[i].Get(), &rtvDesc, m_rtvHeap.Cpu(i));
    }

    // HDR のシーン
    D3D12_CLEAR_VALUE colorClear = {};
    colorClear.Format            = kHdrFormat;
    m_hdrTarget.resource = dx::CreateTexture2D(m_device.Get(), m_width, m_height, kHdrFormat,
                                               D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, kRenderTarget, &colorClear,
                                               L"HdrScene");
    m_hdrTarget.state = kRenderTarget;
    m_device->CreateRenderTargetView(m_hdrTarget.Get(), nullptr, m_rtvHeap.Cpu(kBackBufferCount));

    // 深度バッファ
    D3D12_CLEAR_VALUE depthClear  = {};
    depthClear.Format             = kDepthFormat;
    depthClear.DepthStencil.Depth = 1.0f;
    m_depthBuffer = dx::CreateTexture2D(
        m_device.Get(), m_width, m_height, kDepthFormat,
        D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL | D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE,
        D3D12_RESOURCE_STATE_DEPTH_WRITE, &depthClear, L"DepthBuffer");

    D3D12_DEPTH_STENCIL_VIEW_DESC dsvDesc = {};
    dsvDesc.Format                        = kDepthFormat;
    dsvDesc.ViewDimension                 = D3D12_DSV_DIMENSION_TEXTURE2D;
    m_device->CreateDepthStencilView(m_depthBuffer.Get(), &dsvDesc, m_dsvHeap.Cpu(0));

    m_postProcess.Resize(m_device.Get(), m_hdrTarget.Get(), m_width, m_height);
}

void App::Shutdown()
{
    WaitForGpu();
    DrainDebugMessages();
    LogPrint("Frames: %llu, alive particles: %s, GPU %.3f ms/frame (particle update %.3f ms), %.1f FPS",
             static_cast<unsigned long long>(m_frameNumber), FormatWithCommasUtf8(m_statAliveCount).c_str(),
             m_lastGpuMs, m_lastSimMs, m_lastFps);
    LogPrint("D3D12 debug layer errors/warnings: %u", m_debugMessageCount);
}

// ===========================================================================
// フレーム
// ===========================================================================
bool App::Frame()
{
    LARGE_INTEGER now = {};
    QueryPerformanceCounter(&now);
    const double elapsed = static_cast<double>(now.QuadPart - m_qpcLast.QuadPart) /
                           static_cast<double>(m_qpcFrequency.QuadPart);
    m_qpcLast = now;

    if (m_minimized)
    {
        Sleep(16);
        return true;
    }

    // 処理落ちしても物理が破綻しないよう、1 ステップの最大値を制限する
    const float deltaTime = static_cast<float>(std::min(elapsed, 1.0 / 30.0));

    const bool lastFrame = m_options.exitAfterFrames > 0 && m_frameNumber + 1 >= m_options.exitAfterFrames;
    if (lastFrame && !m_options.screenshotPath.empty())
    {
        m_screenshotThisFrame = true;
        m_screenshotPath      = m_options.screenshotPath;
    }

    UpdateScene(deltaTime);
    RenderFrame();
    UpdateWindowTitle(static_cast<float>(elapsed));
    DrainDebugMessages();

    ++m_frameNumber;
    return !lastFrame;
}

DirectX::XMVECTOR App::CameraPosition() const
{
    const float   cosPitch = std::cos(m_cameraPitch);
    const XMVECTOR offset  = XMVectorSet(std::sin(m_cameraYaw) * cosPitch, std::sin(m_cameraPitch),
                                         -std::cos(m_cameraYaw) * cosPitch, 0.0f);
    return XMVectorAdd(XMLoadFloat3(&m_cameraTarget), XMVectorScale(offset, m_cameraDistance));
}

void App::UpdateScene(float deltaTime)
{
    const float simDt = m_paused ? 0.0f : deltaTime;
    m_time += simDt;

    // --- カメラ ---
    const XMVECTOR eye    = CameraPosition();
    const XMMATRIX view   = XMMatrixLookAtLH(eye, XMLoadFloat3(&m_cameraTarget), XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
    const float    aspect = static_cast<float>(m_width) / static_cast<float>(m_height);
    const XMMATRIX proj   = XMMatrixPerspectiveFovLH(kFieldOfViewY, aspect, kNearZ, kFarZ);

    // --- エミッター: 円を描いて動きながら、外側斜め上へ火花を噴き出す ---
    const XMFLOAT3 previousEmitter = m_emitterPosition;
    if (m_emitterMoving)
    {
        m_emitterPhase += simDt * 0.55f;
    }
    const float radius  = 2.6f;
    m_emitterPosition   = { radius * std::cos(m_emitterPhase), 1.3f + 0.35f * std::sin(m_emitterPhase * 2.3f),
                            radius * std::sin(m_emitterPhase) };
    const XMVECTOR outward   = XMVector3Normalize(XMVectorSet(m_emitterPosition.x, 0.0f, m_emitterPosition.z, 0.0f));
    const XMVECTOR direction = XMVector3Normalize(XMVectorAdd(XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f),
                                                              XMVectorScale(outward, 0.3f)));

    // --- 今フレームに発生させる数 (端数は次フレームへ繰り越す) ---
    const uint32_t emitRate = kEmitRates[m_emitRateIndex];
    m_emitAccumulator += static_cast<double>(emitRate) * simDt;
    const uint32_t emitCount = static_cast<uint32_t>(m_emitAccumulator);
    m_emitAccumulator -= emitCount;

    uint32_t burstCount = 0;
    if (m_burstRequested)
    {
        burstCount       = m_paused ? 0 : kBurstCount;
        m_burstRequested = false;
    }

    // --- 定数バッファ (行列は HLSL 側で mul(v, M) とするため転置して格納) ---
    shader::FrameConstants& c = m_constants;
    XMStoreFloat4x4(&c.viewMatrix, XMMatrixTranspose(view));
    XMStoreFloat4x4(&c.projMatrix, XMMatrixTranspose(proj));
    XMStoreFloat4x4(&c.viewProjMatrix, XMMatrixTranspose(XMMatrixMultiply(view, proj)));
    XMStoreFloat3(&c.cameraPosition, eye);
    c.time                = static_cast<float>(m_time);
    c.emitterPosition     = m_emitterPosition;
    c.deltaTime           = simDt;
    c.emitterPrevPosition = (m_frameNumber == 0) ? m_emitterPosition : previousEmitter;
    c.emitCount           = burstCount + emitCount;
    XMStoreFloat3(&c.emitterDirection, direction);
    c.emitSpread      = 0.4f;
    c.gravity         = { 0.0f, m_gravityEnabled ? -kGravity : 0.0f, 0.0f };
    c.drag            = kDrag;
    c.burstPosition   = m_burstPosition;
    c.burstCount      = burstCount;
    c.speedRange      = { 3.0f, 8.0f };
    c.lifeRange       = { 1.2f, 2.8f };
    c.burstSpeedRange = { 2.0f, 9.0f };
    c.sizeRange       = { 0.008f, 0.02f };
    c.bounce          = kBounce;
    c.friction        = kFriction;
    c.floorHeight     = kFloorHeight;
    c.streakLength    = kStreakLength;
    c.screenSize      = { static_cast<float>(m_width), static_cast<float>(m_height) };
    // 放出量を増やしたときに真っ白な塊にならないよう、1 粒あたりの明るさを少し下げる
    c.sparkBrightness = std::min(1.0f, std::pow(40000.0f / std::max(emitRate, 1u), 0.35f));
    c.emitterLight    = emitRate > 0 ? 0.8f * std::sqrt(std::min(emitRate / 40000.0f, 4.0f)) *
                                        (0.85f + 0.15f * std::sin(static_cast<float>(m_time) * 37.0f))
                                     : 0.0f;
    c.randomSeed      = XorShift32(m_rngState);
    c.maxParticles    = m_particles.MaxParticles();
}

void App::RenderFrame()
{
    FrameResources& frame = m_frames[m_frameIndex];

    // このフレーム用のリソース (アロケータ / 定数バッファ / 読み戻し領域) を GPU が使い終わるまで待つ
    WaitForFenceValue(frame.fenceValue);
    ReadFrameStats(m_frameIndex);

    memcpy(frame.constantsMapped, &m_constants, sizeof(m_constants));
    const D3D12_GPU_VIRTUAL_ADDRESS frameConstants = frame.constantBuffer->GetGPUVirtualAddress();

    THROW_IF_FAILED(frame.allocator->Reset());
    THROW_IF_FAILED(m_commandList->Reset(frame.allocator.Get(), nullptr));
    ID3D12GraphicsCommandList* cmd = m_commandList.Get();

    const UINT queryBase = m_frameIndex * kTimestampsPerFrame;
    cmd->EndQuery(m_queryHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, queryBase + 0);

    // -----------------------------------------------------------------------
    // 1) GPU パーティクルの更新 (コンピュートシェーダー)
    // -----------------------------------------------------------------------
    if (m_resetRequested)
    {
        m_particles.Reset(cmd, frameConstants);
        m_resetRequested = false;
    }
    if (!m_paused)
    {
        m_particles.Update(cmd, frameConstants);
    }
    m_particles.CopyCounters(cmd, m_counterReadback.Get(), UINT64(m_frameIndex) * shader::kCounterBufferSize);
    cmd->EndQuery(m_queryHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, queryBase + 1);

    // -----------------------------------------------------------------------
    // 2) シーンを HDR ターゲットへ描画 (床 → 火花)
    // -----------------------------------------------------------------------
    dx::BarrierBatch barriers;
    barriers.Transition(m_hdrTarget, kRenderTarget);
    barriers.Flush(cmd);

    const D3D12_CPU_DESCRIPTOR_HANDLE hdrRtv = m_rtvHeap.Cpu(kBackBufferCount);
    const D3D12_CPU_DESCRIPTOR_HANDLE dsv    = m_dsvHeap.Cpu(0);
    const float clearColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    cmd->ClearRenderTargetView(hdrRtv, clearColor, 0, nullptr);
    cmd->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
    cmd->OMSetRenderTargets(1, &hdrRtv, FALSE, &dsv);

    const D3D12_VIEWPORT viewport = { 0.0f, 0.0f, static_cast<float>(m_width), static_cast<float>(m_height), 0.0f, 1.0f };
    const D3D12_RECT     scissor  = { 0, 0, static_cast<LONG>(m_width), static_cast<LONG>(m_height) };
    cmd->RSSetViewports(1, &viewport);
    cmd->RSSetScissorRects(1, &scissor);

    cmd->SetGraphicsRootSignature(m_floorRootSignature.Get());
    cmd->SetPipelineState(m_floorPso.Get());
    cmd->SetGraphicsRootConstantBufferView(0, frameConstants);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    cmd->DrawInstanced(4, 1, 0, 0);

    m_particles.Render(cmd, frameConstants);
    cmd->EndQuery(m_queryHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, queryBase + 2);

    // -----------------------------------------------------------------------
    // 3) ブルーム + トーンマップ → バックバッファ
    // -----------------------------------------------------------------------
    const UINT      backBufferIndex = m_swapChain->GetCurrentBackBufferIndex();
    ID3D12Resource* backBuffer      = m_backBuffers[backBufferIndex].Get();

    D3D12_RESOURCE_BARRIER toRenderTarget = dx::Transition(backBuffer, D3D12_RESOURCE_STATE_PRESENT, kRenderTarget);
    cmd->ResourceBarrier(1, &toRenderTarget);

    m_postProcess.Render(cmd, m_hdrTarget, m_rtvHeap.Cpu(backBufferIndex), m_postSettings);

    D3D12_RESOURCE_STATES backBufferState = kRenderTarget;
    if (m_screenshotThisFrame)
    {
        // スクリーンショット: バックバッファをリードバックバッファへコピー
        D3D12_RESOURCE_BARRIER toCopy = dx::Transition(backBuffer, kRenderTarget, D3D12_RESOURCE_STATE_COPY_SOURCE);
        cmd->ResourceBarrier(1, &toCopy);
        backBufferState = D3D12_RESOURCE_STATE_COPY_SOURCE;

        // 行ピッチは 256 バイト境界に揃えられる (最終行だけは画素ぶんの長さしかない)
        const D3D12_RESOURCE_DESC desc = backBuffer->GetDesc();
        m_device->GetCopyableFootprints(&desc, 0, 1, 0, &m_screenshotFootprint, nullptr, nullptr,
                                        &m_screenshotTotalBytes);
        if (!m_screenshotReadback || m_screenshotReadback->GetDesc().Width < m_screenshotTotalBytes)
        {
            m_screenshotReadback = dx::CreateBuffer(m_device.Get(), m_screenshotTotalBytes, D3D12_HEAP_TYPE_READBACK,
                                                    D3D12_RESOURCE_FLAG_NONE, L"ScreenshotReadback");
        }

        D3D12_TEXTURE_COPY_LOCATION dst = {};
        dst.pResource                   = m_screenshotReadback.Get();
        dst.Type                        = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint             = m_screenshotFootprint;

        D3D12_TEXTURE_COPY_LOCATION src = {};
        src.pResource                   = backBuffer;
        src.Type                        = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex            = 0;
        cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    }

    D3D12_RESOURCE_BARRIER toPresent = dx::Transition(backBuffer, backBufferState, D3D12_RESOURCE_STATE_PRESENT);
    cmd->ResourceBarrier(1, &toPresent);

    cmd->EndQuery(m_queryHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, queryBase + 3);
    cmd->ResolveQueryData(m_queryHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, queryBase, kTimestampsPerFrame,
                          m_timestampReadback.Get(), UINT64(queryBase) * sizeof(UINT64));

    m_particles.EndFrame(cmd);
    THROW_IF_FAILED(cmd->Close());

    ID3D12CommandList* lists[] = { cmd };
    m_queue->ExecuteCommandLists(1, lists);

    // -----------------------------------------------------------------------
    // 表示
    // -----------------------------------------------------------------------
    const bool    allowTearing = !m_vsync && m_tearingSupported;
    const HRESULT presentResult = m_swapChain->Present(m_vsync ? 1 : 0, allowTearing ? DXGI_PRESENT_ALLOW_TEARING : 0);
    if (presentResult == DXGI_ERROR_DEVICE_REMOVED || presentResult == DXGI_ERROR_DEVICE_RESET)
    {
        DrainDebugMessages();
        ThrowHResult(m_device->GetDeviceRemovedReason(), "IDXGISwapChain::Present (device removed)", __FILE__,
                     __LINE__);
    }
    THROW_IF_FAILED(presentResult);

    frame.fenceValue = ++m_fenceValue;
    THROW_IF_FAILED(m_queue->Signal(m_fence.Get(), frame.fenceValue));
    frame.statsValid = true;
    m_frameIndex     = (m_frameIndex + 1) % kFramesInFlight;

    if (m_screenshotThisFrame)
    {
        m_screenshotThisFrame = false;
        WaitForGpu();
        SaveScreenshot(m_screenshotPath);
    }
}

void App::ReadFrameStats(UINT frameIndex)
{
    if (!m_frames[frameIndex].statsValid)
    {
        return;
    }
    const D3D12_RANGE noWrite = { 0, 0 };

    // 生存数
    {
        const SIZE_T offset    = SIZE_T(frameIndex) * shader::kCounterBufferSize;
        const D3D12_RANGE read = { offset, offset + shader::kCounterBufferSize };
        void* mapped           = nullptr;
        THROW_IF_FAILED(m_counterReadback->Map(0, &read, &mapped));
        const uint32_t* counters = reinterpret_cast<const uint32_t*>(static_cast<const BYTE*>(mapped) + offset);
        m_statAliveCount         = counters[shader::kCounterAliveCountAfterSim / sizeof(uint32_t)];
        m_counterReadback->Unmap(0, &noWrite);
    }

    // GPU 時間
    {
        const SIZE_T offset    = SIZE_T(frameIndex) * kTimestampsPerFrame * sizeof(UINT64);
        const D3D12_RANGE read = { offset, offset + kTimestampsPerFrame * sizeof(UINT64) };
        void* mapped           = nullptr;
        THROW_IF_FAILED(m_timestampReadback->Map(0, &read, &mapped));
        const UINT64* ts = reinterpret_cast<const UINT64*>(static_cast<const BYTE*>(mapped) + offset);
        if (ts[3] >= ts[0] && ts[1] >= ts[0])
        {
            const double toMs = 1000.0 / static_cast<double>(m_timestampFrequency);
            m_statAccumSimMs += static_cast<double>(ts[1] - ts[0]) * toMs;
            m_statAccumGpuMs += static_cast<double>(ts[3] - ts[0]) * toMs;
            ++m_statGpuSamples;
        }
        m_timestampReadback->Unmap(0, &noWrite);
    }
}

void App::UpdateWindowTitle(float deltaTime)
{
    m_titleTimer += deltaTime;
    ++m_titleFrames;

    // 0.5 秒ごとに平均値を更新する
    if (m_titleTimer >= 0.5)
    {
        m_lastFps = m_titleFrames / m_titleTimer;
        if (m_statGpuSamples > 0)
        {
            m_lastSimMs = m_statAccumSimMs / m_statGpuSamples;
            m_lastGpuMs = m_statAccumGpuMs / m_statGpuSamples;
        }
        m_titleTimer     = 0.0;
        m_titleFrames    = 0;
        m_statAccumSimMs = 0.0;
        m_statAccumGpuMs = 0.0;
        m_statGpuSamples = 0;
        m_titleDirty     = true;
    }
    if (!m_titleDirty)
    {
        return;
    }
    m_titleDirty = false;

    wchar_t title[512];
    swprintf_s(title,
               L"DX12 GPU Particles | 火花 %ls / %ls | 放出 %ls 個/秒 | GPU %.2f ms (パーティクル更新 %.3f ms) | "
               L"%.0f FPS%ls%ls%ls%ls",
               FormatWithCommas(m_statAliveCount).c_str(), FormatWithCommas(m_particles.MaxParticles()).c_str(),
               FormatWithCommas(kEmitRates[m_emitRateIndex]).c_str(), m_lastGpuMs, m_lastSimMs, m_lastFps,
               m_paused ? L" | 一時停止中" : L"", m_gravityEnabled ? L"" : L" | 重力 OFF",
               m_postSettings.bloomEnabled ? L"" : L" | ブルーム OFF", m_vsync ? L"" : L" | VSync OFF");
    SetWindowTextW(m_hwnd, title);
}

// ===========================================================================
// 同期
// ===========================================================================
void App::WaitForFenceValue(UINT64 value)
{
    if (m_fence->GetCompletedValue() < value)
    {
        THROW_IF_FAILED(m_fence->SetEventOnCompletion(value, m_fenceEvent));
        WaitForSingleObjectEx(m_fenceEvent, INFINITE, FALSE);
    }
}

void App::WaitForGpu()
{
    if (!m_queue || !m_fence)
    {
        return;
    }
    const UINT64 value = ++m_fenceValue;
    THROW_IF_FAILED(m_queue->Signal(m_fence.Get(), value));
    WaitForFenceValue(value);
}

// ===========================================================================
// ウィンドウ / 入力
// ===========================================================================
void App::OnResize(UINT width, UINT height)
{
    if (width == 0 || height == 0)
    {
        m_minimized = true;
        return;
    }
    m_minimized = false;

    if (!m_swapChain || (width == m_width && height == m_height))
    {
        return;
    }

    // GPU が古いバックバッファ等を使い終わるのを待ってから作り直す
    WaitForGpu();
    for (ComPtr<ID3D12Resource>& backBuffer : m_backBuffers)
    {
        backBuffer.Reset();
    }
    m_hdrTarget.resource.Reset();
    m_depthBuffer.Reset();

    THROW_IF_FAILED(m_swapChain->ResizeBuffers(kBackBufferCount, width, height, kBackBufferFormat,
                                               m_tearingSupported ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0));
    m_width  = width;
    m_height = height;
    CreateSizeDependentResources();
}

void App::OnKeyDown(WPARAM key)
{
    switch (key)
    {
    case VK_SPACE:  // 空中のランダムな位置でバースト
        m_burstPosition  = { RandomRange(m_rngState, -3.0f, 3.0f), RandomRange(m_rngState, 2.5f, 4.5f),
                             RandomRange(m_rngState, -3.0f, 3.0f) };
        m_burstRequested = true;
        break;
    case VK_UP:
        m_emitRateIndex = std::min(m_emitRateIndex + 1, kEmitRateCount - 1);
        break;
    case VK_DOWN:
        m_emitRateIndex = std::max(m_emitRateIndex - 1, 0);
        break;
    case 'M':
        m_emitterMoving = !m_emitterMoving;
        break;
    case 'G':
        m_gravityEnabled = !m_gravityEnabled;
        break;
    case 'P':
        m_paused = !m_paused;
        break;
    case 'R':
        m_resetRequested  = true;
        m_emitAccumulator = 0.0;
        break;
    case 'B':
        m_postSettings.bloomEnabled = !m_postSettings.bloomEnabled;
        break;
    case 'V':
        m_vsync = !m_vsync;
        break;
    case 'S':   // (F12 はデバッガー接続中にブレークするキーなので使わない)
        m_screenshotThisFrame = true;
        m_screenshotPath      = MakeScreenshotFileName();
        break;
    default:
        break;
    }
    m_titleDirty = true;   // タイトルの表示 (状態) をすぐ更新する
}

void App::OnMouseButton(int button, bool down, int x, int y)
{
    if (button == 0)
    {
        m_dragging   = down;
        m_lastMouseX = x;
        m_lastMouseY = y;
    }
    else if (button == 1 && down)
    {
        RequestBurstAtScreenPoint(x, y);
    }
}

void App::OnMouseMove(int x, int y)
{
    if (m_dragging)
    {
        m_cameraYaw   -= (x - m_lastMouseX) * 0.006f;
        m_cameraPitch += (y - m_lastMouseY) * 0.006f;
        m_cameraPitch  = std::clamp(m_cameraPitch, 0.03f, 1.45f);
    }
    m_lastMouseX = x;
    m_lastMouseY = y;
}

void App::OnMouseWheel(int delta)
{
    m_cameraDistance *= std::pow(0.88f, delta / static_cast<float>(WHEEL_DELTA));
    m_cameraDistance  = std::clamp(m_cameraDistance, 2.5f, 60.0f);
}

void App::RequestBurstAtScreenPoint(int x, int y)
{
    // マウス位置から視線を飛ばし、床との交点の少し上でバーストさせる
    const XMMATRIX view = XMMatrixTranspose(XMLoadFloat4x4(&m_constants.viewMatrix));
    const XMMATRIX proj = XMMatrixTranspose(XMLoadFloat4x4(&m_constants.projMatrix));
    const XMMATRIX inverseViewProj = XMMatrixInverse(nullptr, XMMatrixMultiply(view, proj));

    const float ndcX = 2.0f * (x + 0.5f) / m_width - 1.0f;
    const float ndcY = 1.0f - 2.0f * (y + 0.5f) / m_height;
    const XMVECTOR nearPoint = XMVector3TransformCoord(XMVectorSet(ndcX, ndcY, 0.0f, 1.0f), inverseViewProj);
    const XMVECTOR farPoint  = XMVector3TransformCoord(XMVectorSet(ndcX, ndcY, 1.0f, 1.0f), inverseViewProj);
    const XMVECTOR ray       = XMVectorSubtract(farPoint, nearPoint);

    const float rayY = XMVectorGetY(ray);
    if (std::fabs(rayY) < 1e-6f)
    {
        return;
    }
    const float t = (kFloorHeight - XMVectorGetY(nearPoint)) / rayY;
    if (t < 0.0f || t > 1.0f)
    {
        return;   // 床に当たらない (空を指している)
    }
    XMStoreFloat3(&m_burstPosition, XMVectorAdd(nearPoint, XMVectorScale(ray, t)));
    m_burstPosition.y = kFloorHeight + 0.4f;
    m_burstRequested  = true;
}

// ===========================================================================
// デバッグ / スクリーンショット
// ===========================================================================
void App::DrainDebugMessages()
{
    if (!m_infoQueue)
    {
        return;
    }
    const UINT64 count = m_infoQueue->GetNumStoredMessagesAllowedByRetrievalFilter();
    for (UINT64 i = 0; i < count; ++i)
    {
        SIZE_T length = 0;
        if (FAILED(m_infoQueue->GetMessage(i, nullptr, &length)) || length == 0)
        {
            continue;
        }
        std::vector<char> buffer(length);
        D3D12_MESSAGE*    message = reinterpret_cast<D3D12_MESSAGE*>(buffer.data());
        if (FAILED(m_infoQueue->GetMessage(i, message, &length)))
        {
            continue;
        }
        const char* severity = "MESSAGE";
        switch (message->Severity)
        {
        case D3D12_MESSAGE_SEVERITY_CORRUPTION: severity = "CORRUPTION"; break;
        case D3D12_MESSAGE_SEVERITY_ERROR:      severity = "ERROR"; break;
        case D3D12_MESSAGE_SEVERITY_WARNING:    severity = "WARNING"; break;
        case D3D12_MESSAGE_SEVERITY_INFO:       severity = "INFO"; break;
        default: break;
        }
        LogPrint("[D3D12 %s] %s", severity, message->pDescription);
        if (message->Severity <= D3D12_MESSAGE_SEVERITY_WARNING)
        {
            ++m_debugMessageCount;
        }
    }
    m_infoQueue->ClearStoredMessages();
}

std::wstring App::MakeScreenshotFileName() const
{
    SYSTEMTIME time = {};
    GetLocalTime(&time);
    wchar_t name[64];
    swprintf_s(name, L"screenshot_%04u%02u%02u_%02u%02u%02u.png", time.wYear, time.wMonth, time.wDay, time.wHour,
               time.wMinute, time.wSecond);
    return name;
}

void App::SaveScreenshot(const std::wstring& path)
{
    try
    {
        const UINT width    = m_screenshotFootprint.Footprint.Width;
        const UINT height   = m_screenshotFootprint.Footprint.Height;
        const UINT rowPitch = m_screenshotFootprint.Footprint.RowPitch;

        // RGBA (GPU) → BGRA (WIC) に並べ替える
        std::vector<BYTE> pixels(size_t(width) * height * 4);
        const D3D12_RANGE read = { 0, static_cast<SIZE_T>(m_screenshotTotalBytes) };
        void* mapped = nullptr;
        THROW_IF_FAILED(m_screenshotReadback->Map(0, &read, &mapped));
        const BYTE* source = static_cast<const BYTE*>(mapped) + m_screenshotFootprint.Offset;
        for (UINT y = 0; y < height; ++y)
        {
            const BYTE* srcRow = source + size_t(y) * rowPitch;
            BYTE*       dstRow = pixels.data() + size_t(y) * width * 4;
            for (UINT x = 0; x < width; ++x)
            {
                dstRow[x * 4 + 0] = srcRow[x * 4 + 2];
                dstRow[x * 4 + 1] = srcRow[x * 4 + 1];
                dstRow[x * 4 + 2] = srcRow[x * 4 + 0];
                dstRow[x * 4 + 3] = 255;
            }
        }
        const D3D12_RANGE noWrite = { 0, 0 };
        m_screenshotReadback->Unmap(0, &noWrite);

        // WIC で PNG に書き出す
        ComPtr<IWICImagingFactory> factory;
        THROW_IF_FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                         IID_PPV_ARGS(&factory)));
        ComPtr<IWICStream> stream;
        THROW_IF_FAILED(factory->CreateStream(&stream));
        THROW_IF_FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE));
        ComPtr<IWICBitmapEncoder> encoder;
        THROW_IF_FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder));
        THROW_IF_FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache));
        ComPtr<IWICBitmapFrameEncode> frame;
        THROW_IF_FAILED(encoder->CreateNewFrame(&frame, nullptr));
        THROW_IF_FAILED(frame->Initialize(nullptr));
        THROW_IF_FAILED(frame->SetSize(width, height));
        WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
        THROW_IF_FAILED(frame->SetPixelFormat(&format));
        if (format != GUID_WICPixelFormat32bppBGRA)
        {
            throw std::runtime_error("PNG エンコーダーが 32bpp BGRA に対応していません");
        }
        THROW_IF_FAILED(frame->WritePixels(height, width * 4, static_cast<UINT>(pixels.size()), pixels.data()));
        THROW_IF_FAILED(frame->Commit());
        THROW_IF_FAILED(encoder->Commit());

        LogPrint("Screenshot saved: %s", WideToUtf8(path).c_str());
    }
    catch (const std::exception& e)
    {
        LogPrint("Screenshot failed: %s", e.what());
    }
}
