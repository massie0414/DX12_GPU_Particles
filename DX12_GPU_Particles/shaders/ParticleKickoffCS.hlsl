// ParticleKickoffCS.hlsl  (1 スレッドだけで実行)
//
// フレームの最初に GPU 上のカウンタを見て、
//   - 実際に発生させる数 (= min(要求数, 空きスロット数)) を決め、
//   - 発生 / シミュレーション用の Dispatch 引数を間接引数バッファに書き込む。
// CPU は GPU 上の生存数を知らなくてもよい (読み戻しによる待ちが発生しない)。

#include "ParticleComputeCommon.hlsli"

[numthreads(1, 1, 1)]
void main()
{
    // 前フレームのシミュレーション後に生き残った数 = 今フレームの入力リストの要素数
    uint aliveCount = g_Counters.Load(kCounterAliveCountAfterSim);
    uint deadCount  = g_Counters.Load(kCounterDeadCount);
    uint emit       = min(emitCount, deadCount);

    // 発生分の領域をここでまとめて確保しておく:
    //   デッドリストの末尾 emit 個 [deadCount - emit, deadCount) を取り出し、
    //   生存リストの末尾 [aliveCount, aliveCount + emit) に追加する。
    g_Counters.Store(kCounterAliveCount, aliveCount + emit);
    g_Counters.Store(kCounterAliveCountAfterSim, 0);
    g_Counters.Store(kCounterDeadCount, deadCount - emit);
    g_Counters.Store(kCounterEmitCount, emit);

    uint emitGroups     = (emit + PARTICLE_GROUP_SIZE - 1) / PARTICLE_GROUP_SIZE;
    uint simulateGroups = (aliveCount + emit + PARTICLE_GROUP_SIZE - 1) / PARTICLE_GROUP_SIZE;
    g_IndirectArgs.Store3(kArgsEmitDispatch, uint3(emitGroups, 1, 1));
    g_IndirectArgs.Store3(kArgsSimulateDispatch, uint3(simulateGroups, 1, 1));
}
