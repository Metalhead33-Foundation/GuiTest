// Ocean assemble: parity flip, Jacobian, displacement, slopes, foam (carried across frames when
// `timing.w > 0.5`) and cascade 0's buoyancy, all cascades in one dispatch over layered storage
// images. Mirrors `Gfx::assembleOceanMaps` and Acerola's `CS_AssembleMaps`.
//
// Output contract: `displacementTextures` is `(lambda Dx, Dy, lambda Dz, foam)` per layer,
// `slopeTextures` is `(dDy/dx, dDy/dz) / (1 + |lambda dD/dx|)`, `buoyancyTexture` is cascade 0's
// `Dy`. The spectrum buffer holds the FFT'd complex planes; `(-1)^(x + y)` shifts the spectrum's
// `N / 2` zero frequency back to the origin.
#include "ocean_common.hlsl"

[[vk::binding(0, 3)]] StructuredBuffer<float4> spectrum : register(t0);
[[vk::binding(0, 4)]] RWTexture2DArray<float4> displacementTextures : register(u0);
[[vk::binding(1, 4)]] RWTexture2DArray<float2> slopeTextures : register(u1);
[[vk::binding(2, 4)]] RWTexture2D<float> buoyancyTexture : register(u2);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const uint n = max(ocean.layout.x, 1u);
    const uint cascades = max(ocean.layout.y, 1u);
    if (id.x >= n || id.y >= n) {
        return;
    }
    const uint texels = n * n;
    const uint index = id.y * n + id.x;
    const float lambda = ocean.timing.z;
    const float decay = exp(-ocean.foam.x);
    const float parity = ((id.x + id.y) % 2u == 0u) ? 1.0 : -1.0;
    for (uint cascade = 0u; cascade < cascades; ++cascade) {
        const float4 plane = spectrum[(cascade * 2u) * texels + index] * parity;
        const float4 slopePlane = spectrum[(cascade * 2u + 1u) * texels + index] * parity;
        const float2 dxdz = plane.xy;
        const float2 dydxz = plane.zw;
        const float2 dyxdyz = slopePlane.xy;
        const float2 dxxdzz = slopePlane.zw;
        const float jacobian = (1.0 + lambda * dxxdzz.x) * (1.0 + lambda * dxxdzz.y)
            - lambda * lambda * dydxz.y * dydxz.y;
        const float3 displacement = float3(lambda * dxdz.x, dydxz.x, lambda * dxdz.y);
        const float2 slopes = float2(dyxdyz.x / (1.0 + abs(lambda * dxxdzz.x)),
                                      dyxdyz.y / (1.0 + abs(lambda * dxxdzz.y)));
        float foam = 0.0;
        if (ocean.timing.w > 0.5) {
            foam = displacementTextures[uint3(id.xy, cascade)].a;
        }
        foam = saturate(foam * decay);
        const float biased = max(0.0, -(jacobian - ocean.foam.w));
        if (biased > ocean.foam.z) {
            foam += ocean.foam.y * biased;
        }
        foam = saturate(foam);
        displacementTextures[uint3(id.xy, cascade)] = float4(displacement, foam);
        slopeTextures[uint3(id.xy, cascade)] = slopes;
        if (cascade == 0u) {
            buoyancyTexture[id.xy] = displacement.y;
        }
    }
}
