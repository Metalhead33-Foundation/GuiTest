// Initial ocean spectrum: one thread per wave vector and cascade writes `h0(k)`, the GPU twin of
// `Gfx::initialSpectrumCoefficient`.
//
// Each `h0` is two Box-Muller Gaussian pairs from `procCellRandom2D` (the twin of
// `Euph::Util::Noise::cellRandom2D`), scaled by `sqrt(2 S(ω, θ) |dω/dk| / k Δk²)` and zero at
// `k == 0` or outside `[lowCutoff, highCutoff]`. Output layout:
// `initialSpectrum[cascade * N * N + y * N + x]`. The spectrum is the JONSWAP + TMA / cos^{2s}
// model of `ocean_common.hlsl`; the reference is Acerola's `FFTWater.compute`
// (https://github.com/GarrettGunnell/Water, MIT).
#include "ocean_common.hlsl"

[[vk::binding(0, 3)]] RWStructuredBuffer<float2> initialSpectrum : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const uint n = max(ocean.layout.x, 1u);
    const uint cascades = max(ocean.layout.y, 1u);
    if (id.x >= n || id.y >= n) {
        return;
    }
    const uint texels = n * n;
    for (uint cascade = 0u; cascade < cascades; ++cascade) {
        initialSpectrum[cascade * texels + id.y * n + id.x] =
            oceanInitialCoefficient(id.x, id.y, cascade);
    }
}
