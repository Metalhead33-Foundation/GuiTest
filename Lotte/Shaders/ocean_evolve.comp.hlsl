// Ocean spectrum evolution: pairs `h0(k)` with its conjugate `h0(-k)` (the texel at
// `(N - x) % N, (N - y) % N`), evolves it by the loop-quantised dispersion and writes the eight
// complex channels the FFT transforms (two per cascade: displacement pair, slope pair).
//
// Mirrors `Gfx::evolveSpectrum`. Channel layout: `spectrum[(cascade * 2 + plane) * N * N + y * N + x]`,
// plane 0 = `(Dx + i Dz, Dy + i dDz/dx)`, plane 1 = `(dDy/dx + i dDy/dz, dDx/dx + i dDz/dz)`.
#include "ocean_common.hlsl"

[[vk::binding(0, 3)]] StructuredBuffer<float2> initialSpectrum : register(t0);
[[vk::binding(1, 3)]] RWStructuredBuffer<float4> spectrum : register(u1);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const uint n = max(ocean.layout.x, 1u);
    const uint cascades = max(ocean.layout.y, 1u);
    if (id.x >= n || id.y >= n) {
        return;
    }
    const uint texels = n * n;
    const uint index = id.y * n + id.x;
    const uint conjugateIndex = ((n - id.y) % n) * n + ((n - id.x) % n);
    const float halfN = 0.5 * float(n);
    for (uint cascade = 0u; cascade < cascades; ++cascade) {
        const float deltaK = 6.283185307179586 / oceanCascadePatchSize(cascade);
        const float2 k = (float2(float(id.x), float(id.y)) - halfN) * deltaK;
        const float2 h0 = initialSpectrum[cascade * texels + index];
        const float2 other = initialSpectrum[cascade * texels + conjugateIndex];
        float4 displacementPair;
        float4 slopePair;
        oceanEvolveTexel(h0, float2(other.x, -other.y), k, ocean.timing.x, displacementPair,
                         slopePair);
        spectrum[(cascade * 2u) * texels + index] = displacementPair;
        spectrum[(cascade * 2u + 1u) * texels + index] = slopePair;
    }
}
