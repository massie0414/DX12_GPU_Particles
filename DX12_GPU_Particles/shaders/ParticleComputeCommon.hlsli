// ParticleComputeCommon.hlsli
// パーティクル更新用コンピュートシェーダーのリソース定義。
// レジスタ番号は GpuParticleSystem.cpp のコンピュート用ルートシグネチャと対応している。
//
//   b0 : FrameConstants        (ルート CBV)
//   u0 : g_Particles           パーティクル本体のプール (maxParticles 個)
//   u1 : g_DeadList            空きスロット番号のスタック
//   u2 : g_AliveListCurrent    今フレームの入力となる生存リスト
//   u3 : g_AliveListNext       シミュレーション後の生存リスト (描画に使う / 次フレームの入力)
//   u4 : g_Counters            各リストの要素数など (ShaderShared.h の kCounter*)
//   u5 : g_IndirectArgs        ExecuteIndirect 用の引数 (ShaderShared.h の kArgs*)

#ifndef PARTICLE_COMPUTE_COMMON_HLSLI
#define PARTICLE_COMPUTE_COMMON_HLSLI

#include "ParticleCommon.hlsli"

RWStructuredBuffer<Particle> g_Particles        : register(u0);
RWStructuredBuffer<uint>     g_DeadList         : register(u1);
RWStructuredBuffer<uint>     g_AliveListCurrent : register(u2);
RWStructuredBuffer<uint>     g_AliveListNext    : register(u3);
RWByteAddressBuffer          g_Counters         : register(u4);
RWByteAddressBuffer          g_IndirectArgs     : register(u5);

#endif // PARTICLE_COMPUTE_COMMON_HLSLI
