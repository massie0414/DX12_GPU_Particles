// D3D12Util.cpp

#include "D3D12Util.h"

#include <cstdarg>
#include <cstdio>

namespace
{
FILE* g_logFile = nullptr;
}

// ---------------------------------------------------------------------------
// 文字コード変換
// ---------------------------------------------------------------------------
std::string WideToUtf8(const std::wstring& text)
{
    if (text.empty())
    {
        return {};
    }
    const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0,
                                           nullptr, nullptr);
    std::string result(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length, nullptr,
                        nullptr);
    return result;
}

std::wstring Utf8ToWide(const std::string& text)
{
    if (text.empty())
    {
        return {};
    }
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring result(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length);
    return result;
}

// ---------------------------------------------------------------------------
// エラー処理
// ---------------------------------------------------------------------------
std::string FormatHResult(HRESULT hr)
{
    char code[32];
    sprintf_s(code, "HRESULT 0x%08X", static_cast<unsigned>(hr));
    std::string result = code;

    wchar_t*    message = nullptr;
    const DWORD length  = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
        static_cast<DWORD>(hr), MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), reinterpret_cast<LPWSTR>(&message), 0,
        nullptr);
    if (length > 0 && message != nullptr)
    {
        std::wstring text(message, length);
        LocalFree(message);
        while (!text.empty() && (text.back() == L'\n' || text.back() == L'\r' || text.back() == L' '))
        {
            text.pop_back();
        }
        result += " (" + WideToUtf8(text) + ")";
    }
    return result;
}

void ThrowHResult(HRESULT hr, const char* expression, const char* file, int line)
{
    char buffer[2048];
    sprintf_s(buffer, "%s\n%s\n%s(%d)", FormatHResult(hr).c_str(), expression, file, line);
    LogPrint("ERROR: %s", buffer);
    throw std::runtime_error(buffer);
}

// ---------------------------------------------------------------------------
// ログ
// ---------------------------------------------------------------------------
void LogOpenFile(const std::wstring& path)
{
    LogCloseFile();
    if (_wfopen_s(&g_logFile, path.c_str(), L"wb") != 0)
    {
        g_logFile = nullptr;
        return;
    }
    fputs("\xEF\xBB\xBF", g_logFile);   // UTF-8 の BOM (メモ帳や PowerShell で日本語が化けないように)
}

void LogCloseFile()
{
    if (g_logFile != nullptr)
    {
        fclose(g_logFile);
        g_logFile = nullptr;
    }
}

void LogPrint(const char* format, ...)
{
    char    buffer[4096];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);

    std::string line = buffer;
    line += "\n";

    // ソースは UTF-8 (/utf-8) なので、ワイド文字に直してから出力する (VS の出力ウィンドウで文字化けしない)
    OutputDebugStringW(Utf8ToWide(line).c_str());
    if (g_logFile != nullptr)
    {
        fputs(line.c_str(), g_logFile);
        fflush(g_logFile);
    }
}

namespace dx
{
// ---------------------------------------------------------------------------
// バリア
// ---------------------------------------------------------------------------
D3D12_RESOURCE_BARRIER Transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
{
    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Flags                  = D3D12_RESOURCE_BARRIER_FLAG_NONE;
    barrier.Transition.pResource   = resource;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = before;
    barrier.Transition.StateAfter  = after;
    return barrier;
}

D3D12_RESOURCE_BARRIER UavBarrier(ID3D12Resource* resource)
{
    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type                   = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    barrier.Flags                  = D3D12_RESOURCE_BARRIER_FLAG_NONE;
    barrier.UAV.pResource          = resource;
    return barrier;
}

// ---------------------------------------------------------------------------
// リソース生成
// ---------------------------------------------------------------------------
ComPtr<ID3D12Resource> CreateBuffer(ID3D12Device* device, UINT64 size, D3D12_HEAP_TYPE heapType,
                                    D3D12_RESOURCE_FLAGS flags, const wchar_t* name)
{
    D3D12_HEAP_PROPERTIES heapProps = {};
    heapProps.Type                  = heapType;

    D3D12_RESOURCE_DESC desc = {};
    desc.Dimension           = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width               = size;
    desc.Height              = 1;
    desc.DepthOrArraySize    = 1;
    desc.MipLevels           = 1;
    desc.Format              = DXGI_FORMAT_UNKNOWN;
    desc.SampleDesc.Count    = 1;
    desc.Layout              = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    desc.Flags               = flags;

    D3D12_RESOURCE_STATES initialState = D3D12_RESOURCE_STATE_COMMON;
    if (heapType == D3D12_HEAP_TYPE_UPLOAD)
    {
        initialState = D3D12_RESOURCE_STATE_GENERIC_READ;
    }
    else if (heapType == D3D12_HEAP_TYPE_READBACK)
    {
        initialState = D3D12_RESOURCE_STATE_COPY_DEST;
    }

    ComPtr<ID3D12Resource> buffer;
    THROW_IF_FAILED(device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &desc, initialState, nullptr,
                                                    IID_PPV_ARGS(&buffer)));
    if (name != nullptr)
    {
        buffer->SetName(name);
    }
    return buffer;
}

ComPtr<ID3D12Resource> CreateTexture2D(ID3D12Device* device, UINT width, UINT height, DXGI_FORMAT format,
                                       D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES initialState,
                                       const D3D12_CLEAR_VALUE* clearValue, const wchar_t* name)
{
    D3D12_HEAP_PROPERTIES heapProps = {};
    heapProps.Type                  = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC desc = {};
    desc.Dimension           = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width               = width;
    desc.Height              = height;
    desc.DepthOrArraySize    = 1;
    desc.MipLevels           = 1;
    desc.Format              = format;
    desc.SampleDesc.Count    = 1;
    desc.Layout              = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    desc.Flags               = flags;

    ComPtr<ID3D12Resource> texture;
    THROW_IF_FAILED(device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &desc, initialState,
                                                    clearValue, IID_PPV_ARGS(&texture)));
    if (name != nullptr)
    {
        texture->SetName(name);
    }
    return texture;
}

// ---------------------------------------------------------------------------
// パイプライン
// ---------------------------------------------------------------------------
ComPtr<ID3D12RootSignature> CreateRootSignature(ID3D12Device* device, const D3D12_ROOT_SIGNATURE_DESC& desc,
                                                const wchar_t* name)
{
    ComPtr<ID3DBlob> blob;
    ComPtr<ID3DBlob> error;
    const HRESULT    hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1_0, &blob, &error);
    if (FAILED(hr))
    {
        if (error)
        {
            LogPrint("Root signature error: %s", static_cast<const char*>(error->GetBufferPointer()));
        }
        ThrowHResult(hr, "D3D12SerializeRootSignature", __FILE__, __LINE__);
    }

    ComPtr<ID3D12RootSignature> rootSignature;
    THROW_IF_FAILED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                                IID_PPV_ARGS(&rootSignature)));
    if (name != nullptr)
    {
        rootSignature->SetName(name);
    }
    return rootSignature;
}

ComPtr<ID3D12PipelineState> CreateComputePipeline(ID3D12Device* device, ID3D12RootSignature* rootSignature,
                                                  D3D12_SHADER_BYTECODE computeShader, const wchar_t* name)
{
    D3D12_COMPUTE_PIPELINE_STATE_DESC desc = {};
    desc.pRootSignature                    = rootSignature;
    desc.CS                                = computeShader;

    ComPtr<ID3D12PipelineState> pso;
    THROW_IF_FAILED(device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pso)));
    if (name != nullptr)
    {
        pso->SetName(name);
    }
    return pso;
}

D3D12_RASTERIZER_DESC RasterizerNoCull()
{
    D3D12_RASTERIZER_DESC desc = {};
    desc.FillMode              = D3D12_FILL_MODE_SOLID;
    desc.CullMode              = D3D12_CULL_MODE_NONE;
    desc.FrontCounterClockwise = FALSE;
    desc.DepthBias             = D3D12_DEFAULT_DEPTH_BIAS;
    desc.DepthBiasClamp        = D3D12_DEFAULT_DEPTH_BIAS_CLAMP;
    desc.SlopeScaledDepthBias  = D3D12_DEFAULT_SLOPE_SCALED_DEPTH_BIAS;
    desc.DepthClipEnable       = TRUE;
    desc.MultisampleEnable     = FALSE;
    desc.AntialiasedLineEnable = FALSE;
    desc.ForcedSampleCount     = 0;
    desc.ConservativeRaster    = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;
    return desc;
}

D3D12_BLEND_DESC BlendOpaque()
{
    D3D12_BLEND_DESC desc       = {};
    desc.AlphaToCoverageEnable  = FALSE;
    desc.IndependentBlendEnable = FALSE;
    for (D3D12_RENDER_TARGET_BLEND_DESC& rt : desc.RenderTarget)
    {
        rt.BlendEnable           = FALSE;
        rt.LogicOpEnable         = FALSE;
        rt.SrcBlend              = D3D12_BLEND_ONE;
        rt.DestBlend             = D3D12_BLEND_ZERO;
        rt.BlendOp               = D3D12_BLEND_OP_ADD;
        rt.SrcBlendAlpha         = D3D12_BLEND_ONE;
        rt.DestBlendAlpha        = D3D12_BLEND_ZERO;
        rt.BlendOpAlpha          = D3D12_BLEND_OP_ADD;
        rt.LogicOp               = D3D12_LOGIC_OP_NOOP;
        rt.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    }
    return desc;
}

D3D12_BLEND_DESC BlendAdditive()
{
    D3D12_BLEND_DESC desc = BlendOpaque();
    D3D12_RENDER_TARGET_BLEND_DESC& rt = desc.RenderTarget[0];
    rt.BlendEnable    = TRUE;
    rt.SrcBlend       = D3D12_BLEND_ONE;
    rt.DestBlend      = D3D12_BLEND_ONE;
    rt.BlendOp        = D3D12_BLEND_OP_ADD;
    rt.SrcBlendAlpha  = D3D12_BLEND_ZERO;
    rt.DestBlendAlpha = D3D12_BLEND_ONE;
    rt.BlendOpAlpha   = D3D12_BLEND_OP_ADD;
    return desc;
}

D3D12_DEPTH_STENCIL_DESC DepthDisabled()
{
    D3D12_DEPTH_STENCIL_DESC desc = {};
    desc.DepthEnable              = FALSE;
    desc.DepthWriteMask           = D3D12_DEPTH_WRITE_MASK_ZERO;
    desc.DepthFunc                = D3D12_COMPARISON_FUNC_ALWAYS;
    desc.StencilEnable            = FALSE;
    desc.StencilReadMask          = D3D12_DEFAULT_STENCIL_READ_MASK;
    desc.StencilWriteMask         = D3D12_DEFAULT_STENCIL_WRITE_MASK;
    const D3D12_DEPTH_STENCILOP_DESC stencilOp = { D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP,
                                                   D3D12_STENCIL_OP_KEEP, D3D12_COMPARISON_FUNC_ALWAYS };
    desc.FrontFace = stencilOp;
    desc.BackFace  = stencilOp;
    return desc;
}

D3D12_DEPTH_STENCIL_DESC DepthReadWrite()
{
    D3D12_DEPTH_STENCIL_DESC desc = DepthDisabled();
    desc.DepthEnable              = TRUE;
    desc.DepthWriteMask           = D3D12_DEPTH_WRITE_MASK_ALL;
    desc.DepthFunc                = D3D12_COMPARISON_FUNC_LESS_EQUAL;
    return desc;
}

D3D12_DEPTH_STENCIL_DESC DepthReadOnly()
{
    D3D12_DEPTH_STENCIL_DESC desc = DepthReadWrite();
    desc.DepthWriteMask           = D3D12_DEPTH_WRITE_MASK_ZERO;
    return desc;
}

D3D12_GRAPHICS_PIPELINE_STATE_DESC DefaultGraphicsPipelineDesc(ID3D12RootSignature* rootSignature,
                                                               D3D12_SHADER_BYTECODE vs, D3D12_SHADER_BYTECODE ps,
                                                               DXGI_FORMAT rtvFormat)
{
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = {};
    desc.pRootSignature                     = rootSignature;
    desc.VS                                 = vs;
    desc.PS                                 = ps;
    desc.BlendState                         = BlendOpaque();
    desc.SampleMask                         = UINT_MAX;
    desc.RasterizerState                    = RasterizerNoCull();
    desc.DepthStencilState                  = DepthDisabled();
    desc.InputLayout                        = { nullptr, 0 };
    desc.PrimitiveTopologyType              = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    desc.NumRenderTargets                   = 1;
    desc.RTVFormats[0]                      = rtvFormat;
    desc.DSVFormat                          = DXGI_FORMAT_UNKNOWN;
    desc.SampleDesc.Count                   = 1;
    return desc;
}

// ---------------------------------------------------------------------------
// DescriptorHeap
// ---------------------------------------------------------------------------
void DescriptorHeap::Create(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type, UINT capacity,
                            bool shaderVisible, const wchar_t* name)
{
    D3D12_DESCRIPTOR_HEAP_DESC desc = {};
    desc.Type                       = type;
    desc.NumDescriptors             = capacity;
    desc.Flags = shaderVisible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;

    THROW_IF_FAILED(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&m_heap)));
    if (name != nullptr)
    {
        m_heap->SetName(name);
    }
    m_cpuStart  = m_heap->GetCPUDescriptorHandleForHeapStart();
    m_gpuStart  = shaderVisible ? m_heap->GetGPUDescriptorHandleForHeapStart() : D3D12_GPU_DESCRIPTOR_HANDLE{};
    m_increment = device->GetDescriptorHandleIncrementSize(type);
    m_capacity  = capacity;
}

D3D12_CPU_DESCRIPTOR_HANDLE DescriptorHeap::Cpu(UINT index) const
{
    D3D12_CPU_DESCRIPTOR_HANDLE handle = m_cpuStart;
    handle.ptr += static_cast<SIZE_T>(index) * m_increment;
    return handle;
}

D3D12_GPU_DESCRIPTOR_HANDLE DescriptorHeap::Gpu(UINT index) const
{
    D3D12_GPU_DESCRIPTOR_HANDLE handle = m_gpuStart;
    handle.ptr += static_cast<UINT64>(index) * m_increment;
    return handle;
}

// ---------------------------------------------------------------------------
// BarrierBatch
// ---------------------------------------------------------------------------
void BarrierBatch::Transition(TrackedResource& target, D3D12_RESOURCE_STATES newState)
{
    if (target.state == newState)
    {
        return;
    }
    m_barriers.push_back(dx::Transition(target.Get(), target.state, newState));
    target.state = newState;
}

void BarrierBatch::Uav(ID3D12Resource* resource)
{
    m_barriers.push_back(dx::UavBarrier(resource));
}

void BarrierBatch::Flush(ID3D12GraphicsCommandList* commandList)
{
    if (!m_barriers.empty())
    {
        commandList->ResourceBarrier(static_cast<UINT>(m_barriers.size()), m_barriers.data());
        m_barriers.clear();
    }
}

} // namespace dx
