// ParticleEmitCS.hlsl
//
// 新しい火花を発生させる。1 スレッド = 1 パーティクル。
// Kickoff で確保済みの範囲を使うので、スレッド間の競合 (アトミック操作) は不要。
//   - デッドリストから空きスロット番号を取り出し
//   - パーティクルを初期化し
//   - 今フレームの生存リストの末尾に追加する
// 追加されたパーティクルは、続く Simulate パスでこのフレームのうちに 1 ステップ進められる。

#include "ParticleComputeCommon.hlsli"

[numthreads(PARTICLE_GROUP_SIZE, 1, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    uint emitted = g_Counters.Load(kCounterEmitCount);
    uint i = dispatchThreadId.x;
    if (i >= emitted)
    {
        return;
    }

    // Kickoff 後のカウンタ値から、このスレッドが担当するスロットを求める
    uint deadBase      = g_Counters.Load(kCounterDeadCount);              // 取り出し範囲の先頭
    uint aliveBase     = g_Counters.Load(kCounterAliveCount) - emitted;   // 追加先の先頭
    uint particleIndex = g_DeadList[deadBase + i];

    uint rng = PcgHash(i ^ PcgHash(randomSeed));

    // このフレーム内のどの瞬間に生まれたか [0, 1)。
    // 毎フレーム同じ位置からまとめて生まれると「縞」が見えるため、フレーム内に均等にばらまく。
    float spawnTime = Random01(rng);

    Particle p;
    bool isBurst = i < burstCount;
    float3 origin;
    if (isBurst)
    {
        // バースト: 全方向に飛び散る (花火のような爆発)
        origin       = burstPosition;
        float3 dir   = RandomUnitVector(rng);
        float  speed = lerp(burstSpeedRange.x, burstSpeedRange.y, sqrt(Random01(rng)));
        p.velocity   = dir * speed;
        p.lifetime   = lerp(lifeRange.x, lifeRange.y, Random01(rng)) * 1.25f;
        p.heat       = lerp(0.85f, 1.15f, Random01(rng));
    }
    else
    {
        // 連続放出: 放出方向を中心にした円錐状に噴き出す。
        // エミッターが動いていても線が途切れないよう、前フレームの位置から補間する。
        origin       = lerp(emitterPrevPosition, emitterPosition, spawnTime);
        float3 dir   = normalize(emitterDirection + RandomUnitVector(rng) * emitSpread);
        float  speed = lerp(speedRange.x, speedRange.y, Random01(rng));
        p.velocity   = dir * speed;
        p.lifetime   = lerp(lifeRange.x, lifeRange.y, Random01(rng));
        p.heat       = lerp(0.65f, 1.05f, Random01(rng));
    }

    // Simulate パスがこの後 deltaTime だけ時間を進めるので、
    // 「deltaTime * spawnTime 秒後に origin で生まれる」状態をフレーム先頭まで巻き戻しておく。
    float delay = spawnTime * deltaTime;
    p.age      = -delay;
    p.position = origin - p.velocity * delay;
    p.size     = lerp(sizeRange.x, sizeRange.y, Random01(rng));
    p.seed     = Random01(rng);
    p.bounces  = 0;

    g_Particles[particleIndex] = p;
    g_AliveListCurrent[aliveBase + i] = particleIndex;
}
