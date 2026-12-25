// The screen-space producer (`Gfx::RadianceCascadeProducerPass`, `GFX/LteRadianceCascades.hpp`).
//
// The GPU twin of `Gfx::traceScreenRadianceInterval`: one invocation per (probe, cube-map texel) of
// cascade 0. The ray starts at the probe (the voxel tier's lattice: `(i + 0.5) * probeSpacing`) and
// marches `steps` samples over `[rangeStart, rangeStart + span]`. Each sample is projected with the
// canonical view-projection; a sample outside the frustum, or in front of the recorded depth by
// more than `tolerance`, is empty space and the march continues. The first sample at or behind the
// recorded surface is a hit: that pixel's emission is the interval's radiance, the transmittance is
// zero and the march stops. Every higher level is the existing derive over the same buffer, so the
// chain layout and the read-outs are the voxel tier's.
//
// Nothing here is executed by the test suite - `[gi][cascades]` pins the CPU reference
// (`traceScreenRadianceInterval` / `buildScreenRadianceChain`) and the recorded dispatches.
#include "ibl_common.hlsl"

[[vk::binding(0, 0)]] Texture2D<float4> sceneColour : register(t0);
[[vk::binding(1, 0)]] Texture2D<float> sceneDepth : register(t1);

struct ProducerBlock {
    column_major float4x4 viewProjection;
    column_major float4x4 inverseViewProjection;
    float4 levelInfo;  // x probesX, y probesY, z probesZ, w angularCount (face edge)
    float4 rangeInfo;  // x probeSpacing, y rangeStart, z span, w trace steps
    float4 traceInfo;  // x depth tolerance, y/z/w reserved
};

[[vk::binding(0, 3)]] RWStructuredBuffer<float4> cascadeBuffer : register(u0);
[[vk::binding(1, 3)]] StructuredBuffer<ProducerBlock> producerBlock : register(t1);

// `Gfx::traceScreenRadianceInterval`: midpoint march, the first sample at or behind the surface.
float4 traceScreenInterval(ProducerBlock block, float3 origin, float3 direction, float rangeStart,
                           float span, uint steps, float tolerance, int2 size) {
    const float3 unit = normalize(direction);
    const float step = span / float(max(steps, 1u));
    for (uint index = 0u; index < steps; ++index) {
        const float distance = rangeStart + (float(index) + 0.5) * step;
        const float4 clip = mul(block.viewProjection, float4(origin + unit * distance, 1.0));
        if (!(clip.w > 1e-6)) {
            continue;
        }
        const float3 ndc = clip.xyz / clip.w;
        const float2 uv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
        if (uv.x < 0.0 || uv.x >= 1.0 || uv.y < 0.0 || uv.y >= 1.0) {
            continue;
        }
        const int2 pixel = clamp(int2(uv * float2(size)), int2(0, 0), size - int2(1, 1));
        const float recorded = sceneDepth.Load(int3(pixel, 0));
        if (ndc.z < recorded - tolerance) {
            continue;
        }
        const float3 emission = max(sceneColour.Load(int3(pixel, 0)).rgb, 0.0);
        return float4(emission, 0.0);
    }
    return float4(0.0, 0.0, 0.0, 1.0);
}

[numthreads(64, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const ProducerBlock block = producerBlock[0];
    const uint3 probes = uint3(uint(block.levelInfo.x), uint(block.levelInfo.y),
                               uint(block.levelInfo.z));
    const uint angularCount = uint(block.levelInfo.w);
    const uint directions = 6u * angularCount * angularCount;
    const uint items = probes.x * probes.y * probes.z * directions;
    if (dispatchId.x >= items) {
        return;
    }
    // Flat invocation index -> (probe, cube-map texel), the same layout the derive reads:
    // `(probe * directions) + (face * Q + ty) * Q + tx`.
    const uint texel = dispatchId.x % directions;
    const uint probe = dispatchId.x / directions;
    const uint3 probeIndex = uint3(probe % probes.x, (probe / probes.x) % probes.y,
                                   probe / (probes.x * probes.y));
    const float3 position = (float3(probeIndex) + float3(0.5, 0.5, 0.5)) * block.rangeInfo.x;
    const uint face = texel / (angularCount * angularCount);
    const uint within = texel % (angularCount * angularCount);
    const float2 texelUv = float2((float(within % angularCount) + 0.5) / float(angularCount),
                                  (float(within / angularCount) + 0.5) / float(angularCount));
    const float3 direction = iblFaceDirection(face, texelUv);
    uint width = 1u;
    uint height = 1u;
    sceneDepth.GetDimensions(width, height);
    cascadeBuffer[dispatchId.x] = traceScreenInterval(block, position, direction,
                                                       block.rangeInfo.y, block.rangeInfo.z,
                                                       uint(block.rangeInfo.w), block.traceInfo.x,
                                                       int2(max(int(width), 1),
                                                            max(int(height), 1)));
}
