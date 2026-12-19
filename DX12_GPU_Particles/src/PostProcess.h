// PostProcess.h
//
// HDR シーンにブルーム (光のにじみ) をかけ、トーンマップしてバックバッファへ出力する。
//   1) 縮小: シーン → 1/2 → 1/4 → ... と kBloomLevels 段縮小する
//   2) 拡大: 小さい段から順にテントフィルタで拡大し、1 段大きい段へ加算合成する
//   3) 合成: シーン + ブルーム → ACES トーンマップ → sRGB のバックバッファ

#pragma once

#include "D3D12Util.h"

struct PostProcessSettings
{
    bool  bloomEnabled  = true;
    float bloomStrength = 0.04f;
    float bloomRadius   = 1.0f;
    float exposure      = 1.0f;
    float vignette      = 0.7f;
};

class PostProcess
{
public:
    static constexpr UINT        kBloomLevels = 6;
    static constexpr DXGI_FORMAT kBloomFormat = DXGI_FORMAT_R11G11B10_FLOAT;

    void Initialize(ID3D12Device* device, DXGI_FORMAT sceneFormat, DXGI_FORMAT outputFormat);

    // 画面サイズに依存するリソース (ブルーム用テクスチャとディスクリプタ) を作り直す
    void Resize(ID3D12Device* device, ID3D12Resource* scene, UINT width, UINT height);

    // scene は任意のステートでよい (内部で PIXEL_SHADER_RESOURCE へ遷移する)。
    // 出力先は RENDER_TARGET ステートであること。
    void Render(ID3D12GraphicsCommandList* commandList, dx::TrackedResource& scene,
                D3D12_CPU_DESCRIPTOR_HANDLE outputRtv, const PostProcessSettings& settings);

private:
    struct BloomLevel
    {
        dx::TrackedResource texture;
        UINT                width  = 0;
        UINT                height = 0;
    };

    void DrawFullscreen(ID3D12GraphicsCommandList* commandList, D3D12_CPU_DESCRIPTOR_HANDLE rtv, UINT width,
                        UINT height);

    DXGI_FORMAT m_sceneFormat = DXGI_FORMAT_UNKNOWN;
    UINT        m_width       = 0;
    UINT        m_height      = 0;

    ComPtr<ID3D12RootSignature> m_rootSignature;
    ComPtr<ID3D12PipelineState> m_downsamplePso;
    ComPtr<ID3D12PipelineState> m_upsamplePso;
    ComPtr<ID3D12PipelineState> m_compositePso;

    dx::DescriptorHeap m_srvHeap;   // シェーダーから見える SRV ヒープ: [0] シーン, [1..N] ブルーム各段, [N+1] null
    dx::DescriptorHeap m_rtvHeap;   // ブルーム各段の RTV
    BloomLevel         m_levels[kBloomLevels];
};
