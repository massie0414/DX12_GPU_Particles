// Floor.hlsli
// 床 (グリッド) 描画用の共通定義。

#ifndef FLOOR_HLSLI
#define FLOOR_HLSLI

#include "ShaderShared.h"

static const float kFloorExtent = 30.0f;   // 床の半径 [m]

struct FloorVSOutput
{
    float4 position : SV_Position;
    float3 world    : TEXCOORD0;
};

#endif // FLOOR_HLSLI
