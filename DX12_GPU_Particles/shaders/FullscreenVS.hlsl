// FullscreenVS.hlsl
// 画面全体を覆う大きな三角形 1 枚を SV_VertexID から生成する (頂点バッファ不要)。

#include "PostCommon.hlsli"

FullscreenVSOutput main(uint vertexId : SV_VertexID)
{
    float2 uv = float2((vertexId << 1) & 2, vertexId & 2);   // (0,0), (2,0), (0,2)

    FullscreenVSOutput o;
    o.position = float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    o.uv       = uv;
    return o;
}
