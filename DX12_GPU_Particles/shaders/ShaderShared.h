// ShaderShared.h
//
// C++ と HLSL の両方からインクルードされる共有定義。
// 定数バッファ / 構造化バッファのレイアウトやカウンタのオフセットをここ 1 か所で定義し、
// CPU 側と GPU 側の食い違いを防ぐ。
//
// 注意: HLSL の cbuffer は 16 バイト境界をまたぐ配置ができない (パッキング規則)。
//       C++ 側と同じレイアウトになるよう、float3 の直後には必ず 4 バイトの値を置き、
//       各行がちょうど 16 バイトになるように並べている。

#ifndef SHADER_SHARED_H
#define SHADER_SHARED_H

#ifdef __cplusplus
#include <cstdint>
#include <DirectXMath.h>
namespace shader
{
using uint     = uint32_t;
using float2   = DirectX::XMFLOAT2;
using float3   = DirectX::XMFLOAT3;
using float4   = DirectX::XMFLOAT4;
using float4x4 = DirectX::XMFLOAT4X4;
#define SHARED_CONST static constexpr
#define SHARED_CBUFFER(name, reg) struct name
#else
#define SHARED_CONST static const
#define SHARED_CBUFFER(name, reg) cbuffer name : register(reg)
#endif

// パーティクル用コンピュートシェーダーのスレッドグループサイズ ([numthreads] で使うためマクロ)
#define PARTICLE_GROUP_SIZE 256

// ---------------------------------------------------------------------------
// カウンタバッファ (RWByteAddressBuffer) のバイトオフセット
// ---------------------------------------------------------------------------
SHARED_CONST uint kCounterAliveCount         = 0;   // 現在の生存リストの要素数 (前フレームの生存数 + 今フレームの発生数)
SHARED_CONST uint kCounterAliveCountAfterSim = 4;   // シミュレーション後に生き残った数 (= 描画するインスタンス数)
SHARED_CONST uint kCounterDeadCount          = 8;   // デッドリスト (空きスロットのスタック) の要素数
SHARED_CONST uint kCounterEmitCount          = 12;  // 今フレーム実際に発生させる数 (空きが足りなければ切り詰め)
SHARED_CONST uint kCounterBufferSize         = 16;

// ---------------------------------------------------------------------------
// 間接引数バッファ (ExecuteIndirect 用) のバイトオフセット
// ---------------------------------------------------------------------------
SHARED_CONST uint kArgsEmitDispatch     = 0;   // D3D12_DISPATCH_ARGUMENTS (12 バイト)
SHARED_CONST uint kArgsSimulateDispatch = 12;  // D3D12_DISPATCH_ARGUMENTS (12 バイト)
SHARED_CONST uint kArgsDraw             = 24;  // D3D12_DRAW_ARGUMENTS     (16 バイト)
SHARED_CONST uint kArgsBufferSize       = 40;

// 1 パーティクルあたりの頂点数 (トライアングルストリップの四角形)
SHARED_CONST uint kVerticesPerParticle = 4;

// ---------------------------------------------------------------------------
// GPU 上に置くパーティクル 1 個分のデータ (48 バイト)
// ---------------------------------------------------------------------------
struct Particle
{
    float3 position;   // ワールド座標 [m]
    float  age;        // 発生からの経過時間 [s] (負の値 = このフレームの途中で生まれる予定)
    float3 velocity;   // 速度 [m/s]
    float  lifetime;   // 寿命 [s]。age >= lifetime で消滅
    float  size;       // 半径 [m]
    float  heat;       // 初期温度 (色と明るさのばらつき)
    float  seed;       // パーティクル固有の乱数 [0,1)
    uint   bounces;    // 床で跳ねた回数
};

// ---------------------------------------------------------------------------
// フレーム定数 (コンピュート / 描画で共通、b0)
// ---------------------------------------------------------------------------
SHARED_CBUFFER(FrameConstants, b0)
{
    float4x4 viewMatrix;      // CPU 側で転置して格納する (HLSL 側は mul(v, M))
    float4x4 projMatrix;
    float4x4 viewProjMatrix;

    float3 cameraPosition;      float time;           // 経過時間 [s]
    float3 emitterPosition;     float deltaTime;      // シミュレーションの刻み [s] (一時停止中は 0)
    float3 emitterPrevPosition; uint  emitCount;      // 今フレームに要求する発生数 (バースト分 + 連続放出分)
    float3 emitterDirection;    float emitSpread;     // 放出方向と広がり
    float3 gravity;             float drag;           // 重力加速度 [m/s^2] と空気抵抗係数 [1/s]
    float3 burstPosition;       uint  burstCount;     // バースト (爆発) の中心と個数。先頭 burstCount 個がバースト

    float2 speedRange;          float2 lifeRange;     // 連続放出: 初速 [m/s] / 寿命 [s] の範囲
    float2 burstSpeedRange;     float2 sizeRange;     // バースト初速の範囲 / 半径の範囲 [m]

    float  bounce;              float  friction;      float floorHeight;     float streakLength;
    float2 screenSize;          float  sparkBrightness; float emitterLight;
    uint   randomSeed;          uint   maxParticles;  float2 padding0;
};

// ---------------------------------------------------------------------------
// ポストエフェクト用のルート定数 (b1, 8 DWORD)
// ---------------------------------------------------------------------------
SHARED_CBUFFER(PostConstants, b1)
{
    float2 sourceTexelSize;   // 入力テクスチャの 1 テクセルの UV サイズ
    float  upsampleRadius;    // ブルームのアップサンプル半径 (テクセル単位)
    float  bloomStrength;     // ブルームの強さ
    float  exposure;          // 露出
    float  vignette;          // 周辺減光の強さ
    float2 padding1;
};

#ifdef __cplusplus
} // namespace shader
#endif

#endif // SHADER_SHARED_H
