// Ocean foam diffusion: a conservative 4-neighbour average of the assembled foam field (the alpha
// channel of `ocean_assemble.comp`'s displacement array), blended in by `patch.y` and written to
// a dedicated `R32F` array the water shader samples.
//
// Periodicity: the FFT field wraps, so the neighbours wrap too (`(x + N - 1) % N`). This pass is
// **our extension** - Acerola's `CS_AccumulateFoam` is a stub in the reference commit
// (`_SpectrumTextures[uint3(id.xy, 1)] = 0;`); the temporal carry-over (decay, threshold, add)
// stays in `ocean_assemble.comp`, and the CPU twin is `Gfx::diffuseOceanFoam`.
#include "ocean_common.hlsl"

[[vk::binding(0, 4)]] RWTexture2DArray<float4> displacementTextures : register(u0);
[[vk::binding(1, 4)]] RWTexture2DArray<float> foamTextures : register(u1);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const uint n = max(ocean.layout.x, 1u);
    const uint cascades = max(ocean.layout.y, 1u);
    if (id.x >= n || id.y >= n) {
        return;
    }
    const uint left = (id.x + n - 1u) % n;
    const uint right = (id.x + 1u) % n;
    const uint up = (id.y + n - 1u) % n;
    const uint down = (id.y + 1u) % n;
    const float rate = saturate(ocean.patch.y);
    for (uint cascade = 0u; cascade < cascades; ++cascade) {
        const float centre = displacementTextures[uint3(id.xy, cascade)].a;
        const float mean = 0.25 * (displacementTextures[uint3(left, id.y, cascade)].a
            + displacementTextures[uint3(right, id.y, cascade)].a
            + displacementTextures[uint3(id.x, up, cascade)].a
            + displacementTextures[uint3(id.x, down, cascade)].a);
        foamTextures[uint3(id.xy, cascade)] = saturate(lerp(centre, mean, rate));
    }
}
