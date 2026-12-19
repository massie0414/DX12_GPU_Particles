// ParticleFinishCS.hlsl  (1 スレッドだけで実行)
//
// シミュレーション後の生存数を、描画用の間接引数 (DrawInstanced の引数) に書き込む。
// CPU は生存数を知らないまま ExecuteIndirect で「生き残った数だけ」描画できる。

#include "ParticleComputeCommon.hlsli"

[numthreads(1, 1, 1)]
void main()
{
    uint aliveCount = g_Counters.Load(kCounterAliveCountAfterSim);

    // D3D12_DRAW_ARGUMENTS { VertexCountPerInstance, InstanceCount, StartVertexLocation, StartInstanceLocation }
    g_IndirectArgs.Store4(kArgsDraw, uint4(kVerticesPerParticle, aliveCount, 0, 0));
}
