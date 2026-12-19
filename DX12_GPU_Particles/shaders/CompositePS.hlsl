// CompositePS.hlsl
// HDR のシーンとブルームを合成し、トーンマップしてバックバッファ (sRGB) へ出力する。

#include "PostCommon.hlsli"

// ACES Filmic トーンマップの近似 (Krzysztof Narkowicz)
float3 ACESFilm(float3 x)
{
    const float a = 2.51f;
    const float b = 0.03f;
    const float c = 2.43f;
    const float d = 0.59f;
    const float e = 0.14f;
    return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}

float4 main(FullscreenVSOutput input) : SV_Target
{
    float3 scene = g_Source.Sample(g_LinearClamp, input.uv).rgb;
    float3 bloom = g_Source2.Sample(g_LinearClamp, input.uv).rgb;

    float3 color = (scene + bloom * bloomStrength) * exposure;
    color = ACESFilm(color);

    // 周辺減光
    float2 v = input.uv - 0.5f;
    color *= saturate(1.0f - dot(v, v) * vignette);

    // バックバッファは _SRGB のビューで書き込むので、ここではリニアのまま出力する
    return float4(color, 1.0f);
}
