// BloomUpsamplePS.hlsl
// 1 段小さいテクスチャを 3x3 のテントフィルタで拡大し、加算合成で書き戻す。
// 小さい階層から順に足し合わせることで、半径の大きい滑らかな光のにじみになる。

#include "PostCommon.hlsli"

float4 main(FullscreenVSOutput input) : SV_Target
{
    float2 uv = input.uv;
    float4 d  = sourceTexelSize.xyxy * float4(1.0f, 1.0f, -1.0f, 0.0f) * upsampleRadius;

    float3 s;
    s  = g_Source.Sample(g_LinearClamp, uv - d.xy).rgb;
    s += g_Source.Sample(g_LinearClamp, uv - d.wy).rgb * 2.0f;
    s += g_Source.Sample(g_LinearClamp, uv - d.zy).rgb;
    s += g_Source.Sample(g_LinearClamp, uv + d.zw).rgb * 2.0f;
    s += g_Source.Sample(g_LinearClamp, uv).rgb        * 4.0f;
    s += g_Source.Sample(g_LinearClamp, uv + d.xw).rgb * 2.0f;
    s += g_Source.Sample(g_LinearClamp, uv + d.zy).rgb;
    s += g_Source.Sample(g_LinearClamp, uv + d.wy).rgb * 2.0f;
    s += g_Source.Sample(g_LinearClamp, uv + d.xy).rgb;

    return float4(s * (1.0f / 16.0f), 1.0f);
}
