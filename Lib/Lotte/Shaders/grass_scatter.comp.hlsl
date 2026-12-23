// Grass scatter: one thread per grid cell writes a `GrassInstance` record, the GPU twin of
// `Gfx::initialiseGrassField` (`Lotte/GFX/LteGrass.hpp`).
//
// The reference is Acerola's `GrassPoint.compute` (<https://github.com/GarrettGunnell/Grass>, MIT)
// for the jittered grid + per-blade random scale; the noise and hash are this tree's
// (`procLatticeGradient2D`, `procCellRandom2D`, the twins of `EuphNoise`'s
// `latticeGradient2D`/`cellRandom2D`) so the CPU scatter is exact. The height comes from an `R32F`
// map sampled at the root UV with bilinear filtering, which is the texel-centre convention the CPU
// overload reads through `Elv::Util::bilinearSample`.
#include "procedural_noise.hlsl"

struct GrassInstance {
    float4 position;   // xyz world root, w per-instance hash
    float2 uv;         // world UV across the field
    float displacement; // height sample at the root
    float scale;       // blade height in world units
};

// `Gfx::GrassScatterPass::SettingsBlock`, member for member (48 bytes).
struct GrassSettings {
    uint4 dimensions; // x dimension (cells per side), y seed, z/w reserved
    float4 layout;    // x cell (cellSize * scale), y jitter in world units, z minScale, w maxScale
    float4 placement; // x field extent, y heightBias, z heightRange, w reserved
};
[[vk::binding(0, 2)]] cbuffer GrassBlock : register(b0) { GrassSettings grass; };

[[vk::binding(0, 0)]] Texture2D<float> heightTexture : register(t0);
[[vk::binding(0, 1)]] SamplerState heightSampler : register(s0);
[[vk::binding(0, 3)]] RWStructuredBuffer<GrassInstance> grassInstances : register(u0);

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const uint dimension = max(grass.dimensions.x, 1u);
    const uint index = id.x;
    if (index >= dimension * dimension) {
        return;
    }
    const uint gx = index % dimension;
    const uint gz = index / dimension;
    const uint seed = grass.dimensions.y;
    const float cell = grass.layout.x;
    const float extent = grass.placement.x;
    const float fx = float(gx);
    const float fz = float(gz);
    const float baseX = (fx - 0.5 * float(dimension)) * cell;
    const float baseZ = (fz - 0.5 * float(dimension)) * cell;
    const float jitterX =
        (procLatticeGradient2D(fx * 0.37, fz * 0.37, seed) - 0.5) * 2.0;
    const float jitterZ =
        (procLatticeGradient2D(fx * 0.37 + 19.0, fz * 0.37 + 7.0, seed + 1u) - 0.5) * 2.0;
    const float x = baseX + jitterX * grass.layout.y;
    const float z = baseZ + jitterZ * grass.layout.y;
    const float inverseExtent = extent > 0.0 ? 1.0 / extent : 0.0;
    const float u = saturate((x + 0.5 * extent) * inverseExtent);
    const float v = saturate((z + 0.5 * extent) * inverseExtent);
    const float height = heightTexture.SampleLevel(heightSampler, float2(u, v), 0.0)
        * grass.placement.z;
    const float scaleNoise = procLatticeGradient2D(fx * 0.23 + 3.0, fz * 0.23 - 5.0, seed + 2u);
    const float hash = procCellRandom2D(int(gx), int(gz), seed);
    GrassInstance instance;
    instance.position = float4(x, height + grass.placement.y, z, hash);
    instance.uv = float2(u, v);
    instance.displacement = height;
    instance.scale = grass.layout.z + (grass.layout.w - grass.layout.z) * scaleNoise;
    grassInstances[index] = instance;
}
