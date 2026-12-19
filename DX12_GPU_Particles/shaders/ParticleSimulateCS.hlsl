// ParticleSimulateCS.hlsl
//
// 全生存パーティクルを GPU 上で並列に 1 ステップ進める。1 スレッド = 1 パーティクル。
//   - 寿命 (age) を進め、寿命が尽きたらデッドリストへ返す
//   - 重力・空気抵抗で速度を更新し、位置を積分する
//   - 床に当たったら跳ね返る
//   - 生き残ったものは次の生存リストへ詰めて書き出す (これがそのまま描画の入力になる)

#include "ParticleComputeCommon.hlsli"

groupshared uint gs_aliveCount;
groupshared uint gs_deadCount;
groupshared uint gs_aliveBase;
groupshared uint gs_deadBase;

[numthreads(PARTICLE_GROUP_SIZE, 1, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID, uint groupIndex : SV_GroupIndex)
{
    if (groupIndex == 0)
    {
        gs_aliveCount = 0;
        gs_deadCount  = 0;
    }
    GroupMemoryBarrierWithGroupSync();

    // グループ内同期 (バリア) を使うため早期 return はせず、valid フラグで分岐する
    uint aliveCount = g_Counters.Load(kCounterAliveCount);
    bool valid      = dispatchThreadId.x < aliveCount;

    uint particleIndex = 0;
    bool survived      = false;

    if (valid)
    {
        particleIndex = g_AliveListCurrent[dispatchThreadId.x];
        Particle p    = g_Particles[particleIndex];

        float dt = deltaTime;
        p.age += dt;
        survived = p.age < p.lifetime;

        if (survived)
        {
            // 重力と空気抵抗 (半陰的オイラー法: 先に速度、次に位置)
            p.velocity += gravity * dt;
            p.velocity *= exp(-drag * dt);
            p.position += p.velocity * dt;

            // 床との衝突
            float groundY = floorHeight + p.size;
            if (p.position.y < groundY)
            {
                p.position.y = groundY;
                if (p.velocity.y < -0.5f)
                {
                    // 衝突: 反発係数で跳ね返り、摩擦で水平方向も減速する。
                    // 床に当たった火花は熱を奪われるので、残りの寿命を少し縮める。
                    p.velocity.y   = -p.velocity.y * bounce;
                    p.velocity.xz *= friction;
                    p.lifetime     = p.age + (p.lifetime - p.age) * 0.85f;
                    p.bounces++;
                }
                else
                {
                    // 跳ねる力が尽きたら床の上を滑る
                    p.velocity.y   = 0.0f;
                    p.velocity.xz *= exp(-4.0f * dt);
                }
            }

            g_Particles[particleIndex] = p;
        }
    }

    // 生き残り / 消滅の数をまずグループ内で数える (グループ共有メモリのアトミックは安い)
    uint localSlot = 0;
    if (valid)
    {
        if (survived)
        {
            InterlockedAdd(gs_aliveCount, 1, localSlot);
        }
        else
        {
            InterlockedAdd(gs_deadCount, 1, localSlot);
        }
    }
    GroupMemoryBarrierWithGroupSync();

    // グローバルなカウンタへのアトミック操作はグループにつき 1 回だけにする
    if (groupIndex == 0)
    {
        uint base = 0;
        if (gs_aliveCount > 0)
        {
            g_Counters.InterlockedAdd(kCounterAliveCountAfterSim, gs_aliveCount, base);
        }
        gs_aliveBase = base;

        base = 0;
        if (gs_deadCount > 0)
        {
            g_Counters.InterlockedAdd(kCounterDeadCount, gs_deadCount, base);
        }
        gs_deadBase = base;
    }
    GroupMemoryBarrierWithGroupSync();

    if (valid)
    {
        if (survived)
        {
            g_AliveListNext[gs_aliveBase + localSlot] = particleIndex;   // 次の生存リストへ
        }
        else
        {
            g_DeadList[gs_deadBase + localSlot] = particleIndex;         // 空きスロットとして返却
        }
    }
}
