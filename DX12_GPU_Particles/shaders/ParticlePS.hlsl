// ParticlePS.hlsl
//
// 先端が明るく尾に向かって暗くなるカプセル形状の光の筋を描く。
// ブレンドは加算合成 (ONE, ONE) なので、重なるほど明るく白く飛ぶ。

#include "ParticleCommon.hlsli"

float4 main(ParticleVSOutput input) : SV_Target
{
    // カプセルの中心線 (先端 0 〜 尾 streak) までの距離 (半径単位)
    float s = clamp(input.local.y, 0.0f, input.streak);
    float d = length(float2(input.local.x, input.local.y - s));

    float shape = saturate(1.0f - d);
    shape *= shape;   // 縁ほど柔らかく

    float alongTail = s / max(input.streak, 1e-3f);
    float tailFade  = lerp(1.0f, 0.2f, alongTail);

    return float4(input.color * (shape * tailFade), 0.0f);
}
