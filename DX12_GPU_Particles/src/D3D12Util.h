// D3D12Util.h
// Direct3D 12 の小さなヘルパー群 (エラー処理, ログ, リソース生成, バリア, ディスクリプタヒープ)。
// 外部ライブラリ (d3dx12.h など) に依存せず、Windows SDK だけでビルドできるようにしている。

#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

// ---------------------------------------------------------------------------
// エラー処理
// ---------------------------------------------------------------------------
std::string FormatHResult(HRESULT hr);
[[noreturn]] void ThrowHResult(HRESULT hr, const char* expression, const char* file, int line);

#define THROW_IF_FAILED(expr)                                    \
    do                                                           \
    {                                                            \
        const HRESULT hr_ = (expr);                              \
        if (FAILED(hr_))                                         \
        {                                                        \
            ThrowHResult(hr_, #expr, __FILE__, __LINE__);        \
        }                                                        \
    } while (0)

// ---------------------------------------------------------------------------
// ログ (OutputDebugString と、指定があればログファイルへ出力)
// ---------------------------------------------------------------------------
void LogOpenFile(const std::wstring& path);
void LogCloseFile();
void LogPrint(const char* format, ...);

std::string  WideToUtf8(const std::wstring& text);
std::wstring Utf8ToWide(const std::string& text);

namespace dx
{
constexpr UINT64 AlignUp(UINT64 value, UINT64 alignment)
{
    return (value + alignment - 1) & ~(alignment - 1);
}

// --- バリア ---
D3D12_RESOURCE_BARRIER Transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after);
D3D12_RESOURCE_BARRIER UavBarrier(ID3D12Resource* resource = nullptr);

// --- リソース生成 ---
// バッファの初期ステートはヒープの種類から決まる (DEFAULT: COMMON, UPLOAD: GENERIC_READ, READBACK: COPY_DEST)
ComPtr<ID3D12Resource> CreateBuffer(ID3D12Device* device, UINT64 size, D3D12_HEAP_TYPE heapType,
                                    D3D12_RESOURCE_FLAGS flags, const wchar_t* name);

ComPtr<ID3D12Resource> CreateTexture2D(ID3D12Device* device, UINT width, UINT height, DXGI_FORMAT format,
                                       D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES initialState,
                                       const D3D12_CLEAR_VALUE* clearValue, const wchar_t* name);

// --- パイプライン ---
ComPtr<ID3D12RootSignature> CreateRootSignature(ID3D12Device* device, const D3D12_ROOT_SIGNATURE_DESC& desc,
                                                const wchar_t* name);

ComPtr<ID3D12PipelineState> CreateComputePipeline(ID3D12Device* device, ID3D12RootSignature* rootSignature,
                                                  D3D12_SHADER_BYTECODE computeShader, const wchar_t* name);

// fxc が生成したヘッダー (const BYTE g_Xxx[]) からバイトコードを作る
template <size_t N>
D3D12_SHADER_BYTECODE Bytecode(const BYTE (&data)[N])
{
    return { data, N };
}

// よく使うステートの既定値
D3D12_RASTERIZER_DESC    RasterizerNoCull();
D3D12_BLEND_DESC         BlendOpaque();
D3D12_BLEND_DESC         BlendAdditive();
D3D12_DEPTH_STENCIL_DESC DepthDisabled();
D3D12_DEPTH_STENCIL_DESC DepthReadWrite();
D3D12_DEPTH_STENCIL_DESC DepthReadOnly();

// 頂点入力なし・カリングなし・不透明・深度なし・RT 1 枚の既定値 (必要な所だけ上書きして使う)
D3D12_GRAPHICS_PIPELINE_STATE_DESC DefaultGraphicsPipelineDesc(ID3D12RootSignature* rootSignature,
                                                               D3D12_SHADER_BYTECODE vs, D3D12_SHADER_BYTECODE ps,
                                                               DXGI_FORMAT rtvFormat);

// ---------------------------------------------------------------------------
// ディスクリプタヒープ (インデックスでハンドルを取り出すだけの単純なもの)
// ---------------------------------------------------------------------------
class DescriptorHeap
{
public:
    void Create(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type, UINT capacity, bool shaderVisible,
                const wchar_t* name);

    D3D12_CPU_DESCRIPTOR_HANDLE Cpu(UINT index) const;
    D3D12_GPU_DESCRIPTOR_HANDLE Gpu(UINT index) const;
    ID3D12DescriptorHeap*       Heap() const { return m_heap.Get(); }

private:
    ComPtr<ID3D12DescriptorHeap> m_heap;
    D3D12_CPU_DESCRIPTOR_HANDLE  m_cpuStart = {};
    D3D12_GPU_DESCRIPTOR_HANDLE  m_gpuStart = {};
    UINT                         m_increment = 0;
    UINT                         m_capacity  = 0;
};

// ---------------------------------------------------------------------------
// 現在のリソースステートを覚えておくリソース
// ---------------------------------------------------------------------------
struct TrackedResource
{
    ComPtr<ID3D12Resource> resource;
    D3D12_RESOURCE_STATES  state = D3D12_RESOURCE_STATE_COMMON;

    ID3D12Resource*           Get() const { return resource.Get(); }
    D3D12_GPU_VIRTUAL_ADDRESS GpuAddress() const { return resource->GetGPUVirtualAddress(); }
};

// 複数のバリアをまとめて 1 回の ResourceBarrier で発行する
class BarrierBatch
{
public:
    // ステートが変わる場合だけ遷移バリアを積む
    void Transition(TrackedResource& target, D3D12_RESOURCE_STATES newState);
    // UAV への書き込み完了を待つバリア (nullptr なら全 UAV が対象)
    void Uav(ID3D12Resource* resource = nullptr);
    void Flush(ID3D12GraphicsCommandList* commandList);

private:
    std::vector<D3D12_RESOURCE_BARRIER> m_barriers;
};

} // namespace dx
