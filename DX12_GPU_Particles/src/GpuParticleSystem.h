// GpuParticleSystem.h
//
// GPU パーティクルシステム。
// パーティクルの位置・速度・寿命はすべて GPU のバッファ上にあり、コンピュートシェーダーで並列に更新する。
// 更新結果のバッファはそのまま頂点シェーダーから読んで描画する (CPU への読み戻しは不要)。
//
// 1 フレームの流れ (Update):
//   Kickoff  (1 スレッド)   : GPU 上のカウンタから発生数を決め、Dispatch の間接引数を書く
//   Emit     (間接 Dispatch): デッドリストから空きスロットを取り出し、新しい火花を初期化
//   Simulate (間接 Dispatch): 重力・空気抵抗・床との衝突・寿命を処理し、生存リストを詰め直す
//   Finish   (1 スレッド)   : 生存数を描画用の間接引数 (DrawInstanced) に書く
// 描画 (Render):
//   ExecuteIndirect で生存数ぶんのインスタンスを描画する

#pragma once

#include "D3D12Util.h"
#include "ShaderShared.h"

class GpuParticleSystem
{
public:
    void Initialize(ID3D12Device* device, uint32_t maxParticles, DXGI_FORMAT colorFormat, DXGI_FORMAT depthFormat);

    // すべてのパーティクルを消してデッドリストを初期化する
    void Reset(ID3D12GraphicsCommandList* commandList, D3D12_GPU_VIRTUAL_ADDRESS frameConstants);

    // GPU 上で発生 + シミュレーションを行う
    void Update(ID3D12GraphicsCommandList* commandList, D3D12_GPU_VIRTUAL_ADDRESS frameConstants);

    // 最新の生存パーティクルを描画する (レンダーターゲット・ビューポートは呼び出し側で設定済みのこと)
    void Render(ID3D12GraphicsCommandList* commandList, D3D12_GPU_VIRTUAL_ADDRESS frameConstants);

    // HUD 表示用に GPU 上のカウンタをリードバックバッファへコピーする
    void CopyCounters(ID3D12GraphicsCommandList* commandList, ID3D12Resource* readbackBuffer, UINT64 offset);

    // コマンドリストの最後に呼ぶ。全バッファを COMMON ステートへ戻す。
    // (バッファは ExecuteCommandLists の完了時に暗黙に COMMON へ戻る (decay) ので、記録側もそれに合わせる)
    void EndFrame(ID3D12GraphicsCommandList* commandList);

    uint32_t MaxParticles() const { return m_maxParticles; }

private:
    void SetComputeRoot(ID3D12GraphicsCommandList* commandList, D3D12_GPU_VIRTUAL_ADDRESS frameConstants);

    uint32_t m_maxParticles = 0;

    // --- GPU バッファ ---
    dx::TrackedResource m_particles;      // RWStructuredBuffer<Particle>  パーティクル本体のプール
    dx::TrackedResource m_deadList;       // RWStructuredBuffer<uint>      空きスロット番号のスタック
    dx::TrackedResource m_aliveLists[2];  // RWStructuredBuffer<uint>      生存リスト (毎フレーム入力と出力を入れ替える)
    dx::TrackedResource m_counters;       // RWByteAddressBuffer           カウンタ類
    dx::TrackedResource m_indirectArgs;   // RWByteAddressBuffer           Dispatch / Draw の間接引数

    // 最新のシミュレーション結果が入っている生存リストの番号 (0 or 1)
    UINT m_currentAliveList = 0;

    // --- コンピュート ---
    ComPtr<ID3D12RootSignature>    m_computeRootSignature;
    ComPtr<ID3D12PipelineState>    m_resetPso;
    ComPtr<ID3D12PipelineState>    m_kickoffPso;
    ComPtr<ID3D12PipelineState>    m_emitPso;
    ComPtr<ID3D12PipelineState>    m_simulatePso;
    ComPtr<ID3D12PipelineState>    m_finishPso;
    ComPtr<ID3D12CommandSignature> m_dispatchSignature;

    // --- 描画 ---
    ComPtr<ID3D12RootSignature>    m_renderRootSignature;
    ComPtr<ID3D12PipelineState>    m_renderPso;
    ComPtr<ID3D12CommandSignature> m_drawSignature;
};
