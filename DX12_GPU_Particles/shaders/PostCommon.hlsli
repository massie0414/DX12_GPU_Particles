// PostCommon.hlsli
// ポストエフェクト (ブルーム・トーンマップ) 共通の定義。
//   b1 : PostConstants (ルート定数)
//   t0 : 入力テクスチャ
//   t1 : 2 つ目の入力テクスチャ (合成パスでのみ使用)
//   s0 : リニア / クランプのサンプラー (静的サンプラー)

#ifndef POST_COMMON_HLSLI
#define POST_COMMON_HLSLI

#include "ShaderShared.h"

Texture2D<float4> g_Source      : register(t0);
Texture2D<float4> g_Source2     : register(t1);
SamplerState      g_LinearClamp : register(s0);

struct FullscreenVSOutput
{
    float4 position : SV_Position;
    float2 uv       : TEXCOORD0;
};

#endif // POST_COMMON_HLSLI
