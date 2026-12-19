// ParticleCommon.hlsli
// パーティクル関連シェーダー (コンピュート / 描画) で共通の関数。

#ifndef PARTICLE_COMMON_HLSLI
#define PARTICLE_COMMON_HLSLI

#include "ShaderShared.h"

// ---------------------------------------------------------------------------
// 乱数 (PCG ハッシュ)。スレッドごとに独立した系列を作れる。
// ---------------------------------------------------------------------------
uint PcgHash(uint v)
{
    uint state = v * 747796405u + 2891336453u;
    uint word  = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

// [0, 1) の一様乱数
float Random01(inout uint rngState)
{
    rngState = PcgHash(rngState);
    return asfloat(0x3f800000u | (rngState >> 9)) - 1.0f;
}

// 単位球面上の一様な方向
float3 RandomUnitVector(inout uint rngState)
{
    float z = Random01(rngState) * 2.0f - 1.0f;
    float a = Random01(rngState) * 6.28318530718f;
    float r = sqrt(saturate(1.0f - z * z));
    return float3(r * cos(a), r * sin(a), z);
}

// ---------------------------------------------------------------------------
// 火花の色: 寿命の進み具合 t (0 → 1) に応じて白熱 → 黄 → 橙 → 赤 と冷えていき、最後に消える。
// 戻り値は HDR の放射輝度 (加算合成用)。
// ---------------------------------------------------------------------------
float3 SparkColor(float t, float heat)
{
    float temperature = saturate((1.0f - t) * heat);   // 1 = 白熱, 0 = 冷えた状態

    float3 c = float3(0.80f, 0.10f, 0.02f);                                           // 暗い赤
    c = lerp(c, float3(1.00f, 0.32f, 0.05f), smoothstep(0.05f, 0.35f, temperature));  // 橙
    c = lerp(c, float3(1.00f, 0.66f, 0.25f), smoothstep(0.35f, 0.70f, temperature));  // 黄
    c = lerp(c, float3(1.00f, 0.93f, 0.80f), smoothstep(0.70f, 1.00f, temperature));  // 白

    float intensity = 0.3f + 3.5f * temperature * temperature * temperature;  // 熱いほど強く光る
    float fadeOut   = saturate((1.0f - t) * 4.0f);                             // 寿命の最後 25% で消えていく
    return c * (intensity * fadeOut);
}

// ---------------------------------------------------------------------------
// 描画用の頂点シェーダー出力
// ---------------------------------------------------------------------------
struct ParticleVSOutput
{
    float4 position : SV_Position;
    float3 color    : COLOR0;      // HDR の色 (加算合成)
    float2 local    : TEXCOORD0;   // x: 幅方向 [-1, 1], y: 長さ方向 (先端 0 → 尾 streak)。単位は半径
    nointerpolation float streak : TEXCOORD1;  // 尾の長さ (半径単位)
};

#endif // PARTICLE_COMMON_HLSLI
