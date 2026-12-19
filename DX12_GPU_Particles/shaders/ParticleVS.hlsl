// ParticleVS.hlsl
//
// コンピュートシェーダーが更新したバッファを直接読んで火花を描画する (頂点バッファは使わない)。
// 1 インスタンス = 1 パーティクル、4 頂点のトライアングルストリップ。
// インスタンス数は Finish パスが書いた間接引数 (= 生存数) で決まる。
//
// 火花らしく見せるため、速度方向に引き伸ばした四角形 (モーションブラー風の尾) にする。

#include "ParticleCommon.hlsli"

StructuredBuffer<Particle> g_Particles : register(t0);
StructuredBuffer<uint>     g_AliveList : register(t1);   // シミュレーション後の生存リスト

ParticleVSOutput main(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID)
{
    Particle p = g_Particles[g_AliveList[instanceId]];

    float t      = saturate(p.age / p.lifetime);   // 寿命の進み具合 0 → 1
    float radius = p.size * lerp(1.0f, 0.5f, t);   // 冷えるにつれて細くなる

    // 先端 (現在位置) と尾 (少し前の位置) をビュー空間へ
    float3 headV = mul(float4(p.position, 1.0f), viewMatrix).xyz;
    float3 tailV = mul(float4(p.position - p.velocity * streakLength, 1.0f), viewMatrix).xyz;

    // 遠くの火花が 1 ピクセル未満になってちらつかないよう最小幅を保証し、
    // 太らせた分だけ暗くしてエネルギー (見た目の明るさの総量) を保つ。
    float pixelSize  = 2.0f * max(headV.z, 0.01f) / (projMatrix._22 * screenSize.y);
    float minRadius  = 0.75f * pixelSize;
    float brightness = 1.0f;
    if (radius < minRadius)
    {
        brightness = radius / minRadius;
        radius     = minRadius;
    }

    // ビュー平面上での伸びる方向と、それに直交する方向
    float2 axis    = headV.xy - tailV.xy;
    float  axisLen = length(axis);
    float2 dir     = axisLen > 1e-6f ? axis / axisLen : float2(0.0f, 1.0f);
    float2 side    = float2(-dir.y, dir.x);

    // 頂点 0,1 = 先端側, 2,3 = 尾側。両端は半径分だけ外側に伸ばして丸める
    float sideSign = (vertexId & 1) ? -1.0f : 1.0f;
    bool  isTail   = vertexId >= 2;
    float3 basePos = isTail ? tailV : headV;
    float2 offset  = side * (sideSign * radius) + dir * (isTail ? -radius : radius);

    float streak = axisLen / radius;
    float flicker = 0.75f + 0.25f * sin(time * 45.0f + p.seed * 100.0f);  // 火花のまたたき

    ParticleVSOutput o;
    o.position = mul(float4(basePos.xy + offset, basePos.z, 1.0f), projMatrix);
    o.color    = SparkColor(t, p.heat) * (sparkBrightness * brightness * flicker);
    o.local    = float2(sideSign, isTail ? streak + 1.0f : -1.0f);
    o.streak   = streak;
    return o;
}
