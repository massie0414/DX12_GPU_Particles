// BloomDownsamplePS.hlsl
// 1/2 解像度への縮小 (13 タップのフィルタ)。
// 縮小を繰り返してぼかしの階層 (ミップチェーン) を作る。

#include "PostCommon.hlsli"

float4 main(FullscreenVSOutput input) : SV_Target
{
    float2 uv = input.uv;
    float2 ts = sourceTexelSize;

    float3 a = g_Source.Sample(g_LinearClamp, uv + ts * float2(-2.0f,  2.0f)).rgb;
    float3 b = g_Source.Sample(g_LinearClamp, uv + ts * float2( 0.0f,  2.0f)).rgb;
    float3 c = g_Source.Sample(g_LinearClamp, uv + ts * float2( 2.0f,  2.0f)).rgb;
    float3 d = g_Source.Sample(g_LinearClamp, uv + ts * float2(-2.0f,  0.0f)).rgb;
    float3 e = g_Source.Sample(g_LinearClamp, uv).rgb;
    float3 f = g_Source.Sample(g_LinearClamp, uv + ts * float2( 2.0f,  0.0f)).rgb;
    float3 g = g_Source.Sample(g_LinearClamp, uv + ts * float2(-2.0f, -2.0f)).rgb;
    float3 h = g_Source.Sample(g_LinearClamp, uv + ts * float2( 0.0f, -2.0f)).rgb;
    float3 i = g_Source.Sample(g_LinearClamp, uv + ts * float2( 2.0f, -2.0f)).rgb;
    float3 j = g_Source.Sample(g_LinearClamp, uv + ts * float2(-1.0f,  1.0f)).rgb;
    float3 k = g_Source.Sample(g_LinearClamp, uv + ts * float2( 1.0f,  1.0f)).rgb;
    float3 l = g_Source.Sample(g_LinearClamp, uv + ts * float2(-1.0f, -1.0f)).rgb;
    float3 m = g_Source.Sample(g_LinearClamp, uv + ts * float2( 1.0f, -1.0f)).rgb;

    float3 result = e * 0.125f;
    result += (a + c + g + i) * 0.03125f;
    result += (b + d + f + h) * 0.0625f;
    result += (j + k + l + m) * 0.125f;
    return float4(result, 1.0f);
}
