// FloorVS.hlsl
// 頂点バッファなしで、SV_VertexID から床の四角形 (トライアングルストリップ 4 頂点) を生成する。

#include "Floor.hlsli"

FloorVSOutput main(uint vertexId : SV_VertexID)
{
    float2 corner = float2((vertexId & 1) ? 1.0f : -1.0f, (vertexId & 2) ? 1.0f : -1.0f);
    float3 world  = float3(corner.x * kFloorExtent, floorHeight, corner.y * kFloorExtent);

    FloorVSOutput o;
    o.position = mul(float4(world, 1.0f), viewProjMatrix);
    o.world    = world;
    return o;
}
