// Grass compaction: a 256-thread group scans its block of votes (inclusive Hillis-Steele prefix
// in groupshared memory), reserves one range per block in the near/far indirect arguments with a
// single `InterlockedAdd` on each `instanceCount` word, and scatters the surviving instance
// indices into the compact lists the vertex stage indexes through `SV_InstanceID`.
//
// The arguments are 5-word `DrawIndexedIndirectCommand`s uploaded by the CPU with
// `instanceCount = 0`; their other words (`indexCount`, `firstIndex`, `baseVertex`) are the LOD
// mesh's draw range. That keeps `firstInstance == 0`, which is what makes the one-command
// indirect draw portable to Vulkan 1.0 (no base-instance draw) - the compact list replaces it.
//
// Group order is unspecified, so the *set* of indices in each list is the vote set and the order
// inside a block is stable, but the list is not a byte-for-byte twin of the CPU
// `compactGrassInstances` across blocks.
#include "grass_common.hlsl"

[[vk::binding(0, 3)]] StructuredBuffer<uint> votes : register(t0);
[[vk::binding(1, 3)]] RWStructuredBuffer<uint> nearIndices : register(u1);
[[vk::binding(2, 3)]] RWStructuredBuffer<uint> farIndices : register(u2);
[[vk::binding(3, 3)]] RWStructuredBuffer<uint> nearArgs : register(u3);
[[vk::binding(4, 3)]] RWStructuredBuffer<uint> farArgs : register(u4);
[[vk::binding(5, 3)]] StructuredBuffer<GrassCullSettings> settings : register(t5);

groupshared uint nearScan[256];
groupshared uint farScan[256];
groupshared uint nearReservation;
groupshared uint farReservation;

[numthreads(256, 1, 1)]
void main(uint3 groupId : SV_GroupID, uint3 threadId : SV_GroupThreadID) {
    const uint thread = threadId.x;
    const uint instance = groupId.x * 256u + thread;
    const GrassCullSettings cull = settings[0];
    const uint vote = instance < cull.counts.y ? votes[instance] : 0u;
    nearScan[thread] = vote == 1u ? 1u : 0u;
    farScan[thread] = vote == 2u ? 1u : 0u;
    GroupMemoryBarrierWithGroupSync();
    // Hillis-Steele inclusive scan: the barrier between the read and the write keeps the previous
    // stage's values intact until every thread has read them.
    for (uint offset = 1u; offset < 256u; offset <<= 1u) {
        const uint nearValue = nearScan[thread];
        const uint farValue = farScan[thread];
        const uint nearPrev = thread >= offset ? nearScan[thread - offset] : 0u;
        const uint farPrev = thread >= offset ? farScan[thread - offset] : 0u;
        GroupMemoryBarrierWithGroupSync();
        nearScan[thread] = nearValue + nearPrev;
        farScan[thread] = farValue + farPrev;
        GroupMemoryBarrierWithGroupSync();
    }
    if (thread == 0u) {
        const uint nearTotal = nearScan[255];
        const uint farTotal = farScan[255];
        uint nearOld = 0u;
        uint farOld = 0u;
        if (nearTotal > 0u) {
            InterlockedAdd(nearArgs[1], nearTotal, nearOld);
        }
        if (farTotal > 0u) {
            InterlockedAdd(farArgs[1], farTotal, farOld);
        }
        nearReservation = nearOld;
        farReservation = farOld;
    }
    GroupMemoryBarrierWithGroupSync();
    if (vote == 1u) {
        const uint slot = nearReservation + nearScan[thread] - 1u;
        if (slot < cull.limits.x) {
            nearIndices[slot] = instance;
        }
    } else if (vote == 2u) {
        const uint slot = farReservation + farScan[thread] - 1u;
        if (slot < cull.limits.x) {
            farIndices[slot] = instance;
        }
    }
}
