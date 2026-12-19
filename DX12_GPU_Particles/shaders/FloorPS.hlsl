// FloorPS.hlsl
// 暗い床にアンチエイリアス付きのグリッド線を描き、エミッターの光で照らす。

#include "Floor.hlsli"

// 間隔 1 の格子線までの距離をピクセル単位で返し、線の濃さ (0〜1) にする
float GridLine(float2 coord, float widthInPixels)
{
    float2 fw = max(fwidth(coord), 1e-5f);
    float2 g  = abs(frac(coord - 0.5f) - 0.5f) / fw;
    float  l  = 1.0f - saturate(min(g.x, g.y) / widthInPixels);
    // 遠く (1 ピクセルに何本も入る所) ではモアレになるので消す
    return l * saturate(1.0f - max(fw.x, fw.y) * 2.0f);
}

float4 main(FloorVSOutput input) : SV_Target
{
    float2 coord = input.world.xz;

    float3 color = float3(0.012f, 0.013f, 0.016f);
    color += GridLine(coord, 1.0f) * 0.020f;           // 1m 間隔
    color += GridLine(coord / 5.0f, 1.5f) * 0.045f;    // 5m 間隔

    // エミッター (火花の発生源) の光で床を照らす
    float3 toLight = emitterPosition - input.world;
    float  dist2   = max(dot(toLight, toLight), 1e-4f);
    float  nDotL   = saturate(toLight.y * rsqrt(dist2));
    color += float3(1.0f, 0.42f, 0.12f) * (emitterLight * nDotL / (1.0f + dist2));

    // 床の端に向かってフェードアウト
    float fade = saturate(1.0f - length(coord) / kFloorExtent);
    color *= fade * fade;

    return float4(color, 1.0f);
}
