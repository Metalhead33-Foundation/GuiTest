// The radiance-cascade read-out: the HLSL twin of `Gfx::sampleRadianceCascade` (volume) /
// `mergeRadianceCascades` / `CascadeIrradianceField::irradiance` (`GFX/LteRadianceCascades.hpp`).
//
// The cascade buffer is the one `RadianceCascadePass` / `RadianceCascadeProducerPass` fill: levels
// packed in ladder order, `float4(radiance.rgb, transmittance)` per interval, a probe's cube-map
// texels in `(face * angularCount + ty) * angularCount + tx`. The ladder descriptor is a
// `CascadeLevelInfo` per entry: entry 0 is the header (`layout.x` = level count, 0 when no cascade
// is bound), entries `1..count` are the levels - so a zeroed fallback buffer reads as "no cascade"
// without a frame-uniform flag.
//
// The functions take the buffers as parameters so the including shader owns the bindings, the way
// `ibl_common.hlsl` holds only pure functions.
#ifndef LOTTE_RADIANCE_CASCADE_HLSL
#define LOTTE_RADIANCE_CASCADE_HLSL

#include "ibl_common.hlsl"

// 48 bytes: the CPU's `RadianceCascadeReadoutEntry` (the ladder descriptor the pass writes).
struct CascadeLevelInfo {
    uint4 layout;   // header: x level count; a level: x probesX, y probesY, z probesZ, w face edge
    uint4 offset;   // a level: x first interval of the level in the cascade buffer
    float4 range;   // a level: x probeSpacing, y rangeStart, z rangeEnd, w reserved
};

// `Gfx::sampleRadianceCascade` (volume): trilinear over the probe lattice, bilinear inside the cube
// face `iblCubeFaceUv` picks, the face's border clamped (the `sampleCubemap` rule).
float4 cascadeSampleLevel(StructuredBuffer<float4> intervals, CascadeLevelInfo level,
                          float3 position, float3 direction) {
    const uint3 probes = uint3(level.layout.x, level.layout.y, level.layout.z);
    const uint angularCount = level.layout.w;
    const uint directions = 6u * angularCount * angularCount;
    const uint base = level.offset.x;
    if (probes.x == 0u || probes.y == 0u || probes.z == 0u || angularCount == 0u
        || dot(direction, direction) < 1e-24) {
        return float4(0.0, 0.0, 0.0, 1.0);
    }
    // Probe-index space: probe centres sit at (i + 0.5) * probeSpacing.
    const float3 index = position / max(level.range.x, 1e-6) - float3(0.5, 0.5, 0.5);
    const float3 clamped = clamp(index, 0.0, float3(probes) - 1.0);
    const uint3 low = uint3(clamped);
    const uint3 high = min(low + 1u, probes - 1u);
    const float3 weight = clamped - float3(low);
    // Face and the bilinear stencil inside it.
    uint face = 0u;
    const float2 uv = iblCubeFaceUv(direction, face);
    const float scaledX = clamp(uv.x, 0.0, 1.0) * float(angularCount) - 0.5;
    const float scaledY = clamp(uv.y, 0.0, 1.0) * float(angularCount) - 0.5;
    const int lowerX = int(floor(scaledX));
    const int lowerY = int(floor(scaledY));
    const uint tx0 = uint(clamp(lowerX, 0, int(angularCount) - 1));
    const uint ty0 = uint(clamp(lowerY, 0, int(angularCount) - 1));
    const uint tx1 = min(tx0 + 1u, angularCount - 1u);
    const uint ty1 = min(ty0 + 1u, angularCount - 1u);
    const float ux = clamp(scaledX - float(lowerX), 0.0, 1.0);
    const float uy = clamp(scaledY - float(lowerY), 0.0, 1.0);
    const uint xs[2] = { low.x, high.x };
    const uint ys[2] = { low.y, high.y };
    const uint zs[2] = { low.z, high.z };
    const float wx[2] = { 1.0 - weight.x, weight.x };
    const float wy[2] = { 1.0 - weight.y, weight.y };
    const float wz[2] = { 1.0 - weight.z, weight.z };
    const uint txs[2] = { tx0, tx1 };
    const uint tys[2] = { ty0, ty1 };
    const float fu[2] = { 1.0 - ux, ux };
    const float fv[2] = { 1.0 - uy, uy };
    float4 result = float4(0.0, 0.0, 0.0, 0.0);
    for (uint i = 0u; i < 2u; ++i) {
        for (uint j = 0u; j < 2u; ++j) {
            for (uint k = 0u; k < 2u; ++k) {
                const float spatial = wx[i] * wy[j] * wz[k];
                const uint probe = (zs[k] * probes.y + ys[j]) * probes.x + xs[i];
                for (uint a = 0u; a < 2u; ++a) {
                    for (uint b = 0u; b < 2u; ++b) {
                        const uint texel = (face * angularCount + tys[b]) * angularCount + txs[a];
                        const float w = spatial * fu[a] * fv[b];
                        result += w * intervals[base + probe * directions + texel];
                    }
                }
            }
        }
    }
    return result;
}

// Matches `Lotte::Gfx::ForwardPassCascadeMaxLevels`.
static const uint kCascadeMaxLevels = 8u;

// `Gfx::mergeRadianceCascades` (volume): the levels in ladder order, near to far.
float4 cascadeMerge(StructuredBuffer<float4> intervals, StructuredBuffer<CascadeLevelInfo> ladder,
                    float3 position, float3 direction) {
    const uint levels = min(ladder[0].layout.x, kCascadeMaxLevels);
    float4 merged = float4(0.0, 0.0, 0.0, 1.0);
    for (uint level = 0u; level < levels; ++level) {
        const float4 sampled = cascadeSampleLevel(intervals, ladder[1u + level], position,
                                                  direction);
        merged = float4(merged.rgb + merged.a * sampled.rgb, merged.a * sampled.a);
    }
    return merged;
}

// `Gfx::CascadeIrradianceField::irradiance`: the cosine-weighted mean of the merged chain over the
// six cube-face axes, normalised by the weights - a uniform environment of radiance L answers
// exactly L, which is the ambient convention `shadePbr` states (no `1/pi`).
float3 cascadeIrradiance(StructuredBuffer<float4> intervals, StructuredBuffer<CascadeLevelInfo> ladder,
                         float3 position, float3 normal) {
    const float3 axes[6] = {
        float3(1.0, 0.0, 0.0), float3(-1.0, 0.0, 0.0),
        float3(0.0, 1.0, 0.0), float3(0.0, -1.0, 0.0),
        float3(0.0, 0.0, 1.0), float3(0.0, 0.0, -1.0)
    };
    const float3 unit = dot(normal, normal) > 1e-12 ? normalize(normal) : float3(0.0, 1.0, 0.0);
    float weightSum = 0.0;
    float3 weighted = float3(0.0, 0.0, 0.0);
    for (uint axis = 0u; axis < 6u; ++axis) {
        const float weight = dot(unit, axes[axis]);
        if (weight <= 0.0) {
            continue;
        }
        weighted += weight * cascadeMerge(intervals, ladder, position, axes[axis]).rgb;
        weightSum += weight;
    }
    if (!(weightSum > 1e-6)) {
        // A normal with no support among the six axes: the directional mean of all six.
        float3 sum = float3(0.0, 0.0, 0.0);
        for (uint index = 0u; index < 6u; ++index) {
            sum += cascadeMerge(intervals, ladder, position, axes[index]).rgb;
        }
        return sum / 6.0;
    }
    return weighted / weightSum;
}

#endif // LOTTE_RADIANCE_CASCADE_HLSL
