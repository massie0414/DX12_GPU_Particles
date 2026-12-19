// ParticleResetCS.hlsl
// 全パーティクルを消し、すべてのスロットをデッドリスト (空きスロット) に積み直す。
// 起動時と R キーでのリセット時に 1 回だけ実行する。

#include "ParticleComputeCommon.hlsli"

[numthreads(PARTICLE_GROUP_SIZE, 1, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    uint i = dispatchThreadId.x;

    if (i < maxParticles)
    {
        // デッドリストはスタックとして末尾から取り出すので、
        // 0 番のスロットが最初に使われるよう逆順に並べておく。
        g_DeadList[i]  = maxParticles - 1 - i;
        g_Particles[i] = (Particle)0;
    }

    if (i == 0)
    {
        g_Counters.Store(kCounterAliveCount, 0);
        g_Counters.Store(kCounterAliveCountAfterSim, 0);
        g_Counters.Store(kCounterDeadCount, maxParticles);
        g_Counters.Store(kCounterEmitCount, 0);

        g_IndirectArgs.Store3(kArgsEmitDispatch, uint3(0, 1, 1));
        g_IndirectArgs.Store3(kArgsSimulateDispatch, uint3(0, 1, 1));
        g_IndirectArgs.Store4(kArgsDraw, uint4(kVerticesPerParticle, 0, 0, 0));
    }
}
