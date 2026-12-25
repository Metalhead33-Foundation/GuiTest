// The 3D (volume) radiance-cascade build (`Gfx::RadianceCascadePass`, `GFX/LteRadianceCascades.hpp`).
//
// The volume twin of `radiance_cascade.comp`. One dispatch per cascade; mode 0 traces cascade 0
// (each invocation is one (probe, cube-map texel) interval, marched through the voxel field), mode 1
// derives a coarser cascade from the level before it with the paper's shift
// `L[a+x, b+x](p, w) = L[a, b](p + x w, w)`: sample the previous level at `p + span_{i-1} * w`
// with the same direction, trilinearly over the eight surrounding probes and bilinearly inside the
// cube face.
//
// The probe's angular grid is a cube map in the tree's own convention (`ibl_common.hlsl`,
// `Material::cubemapFaceUv` / `cubemapFaceDirection`): face order `+X,-X,+Y,-Y,+Z,-Z`, uv as in
// `CubemapImage`. Texel layout inside a probe's slot:
// `(face * angularCount + ty) * angularCount + tx`.
//
// Nothing here is executed by the test suite - `[gi][cascades]` pins the CPU reference the two
// modes transcribe and the recorded dispatches.
#include "ibl_common.hlsl"

struct CascadeBlock3D {
    uint4 levelInfo;    // x level index, y mode (0 trace, 1 merge), z probesX, w probesY
    uint4 levelInfo2;   // x probesZ, y angularCount (face edge), z result offset, w previous offset
    uint4 previousInfo; // x/y/z previous probes, w previous angularCount
    float4 rangeInfo;   // x rangeStart, y span, z probeSpacing, w previous probe spacing
    uint4 fieldInfo;    // x/y/z field voxel dimensions, w trace steps
    float4 fieldInfo2;  // x field cell size, y/z/w reserved
};

[[vk::binding(0, 3)]] RWStructuredBuffer<float4> cascadeBuffer : register(u0);
[[vk::binding(1, 3)]] StructuredBuffer<float4> fieldBuffer : register(t1);
[[vk::binding(2, 3)]] StructuredBuffer<CascadeBlock3D> cascadeBlock : register(t2);

// Nearest-voxel emission/opacity at a world position; outside the volume is vacuum.
float4 voxelCell(float3 position, float cellSize, uint3 fieldSize) {
    const float3 cell = floor(position / cellSize);
    if (cell.x < 0.0 || cell.y < 0.0 || cell.z < 0.0
        || cell.x >= float(fieldSize.x) || cell.y >= float(fieldSize.y)
        || cell.z >= float(fieldSize.z)) {
        return float4(0.0, 0.0, 0.0, 0.0);
    }
    const uint index = (uint(cell.z) * fieldSize.y + uint(cell.y)) * fieldSize.x + uint(cell.x);
    return fieldBuffer[index];
}

// `Gfx::traceRadianceInterval` (volume): midpoint march, emission in front of each voxel's occlusion.
float4 traceVolumeInterval(float3 origin, float3 direction, float rangeStart, float span,
                           uint steps, float cellSize, uint3 fieldSize) {
    const float3 unit = normalize(direction);
    const float step = span / float(max(steps, 1u));
    float3 radiance = float3(0.0, 0.0, 0.0);
    float transmittance = 1.0;
    for (uint index = 0u; index < steps; ++index) {
        const float distance = rangeStart + (float(index) + 0.5) * step;
        const float4 cell = voxelCell(origin + unit * distance, cellSize, fieldSize);
        radiance += transmittance * max(cell.rgb, 0.0);
        transmittance *= 1.0 - saturate(cell.a);
        if (!(transmittance > 0.0)) {
            transmittance = 0.0;
            break;
        }
    }
    return float4(radiance, transmittance);
}

// `Gfx::sampleRadianceCascade` (volume): trilinear over the probe lattice, bilinear inside the
// cube face `iblCubeFaceUv` picks, the face's border clamped (the `sampleCubemap` rule).
float4 sampleVolumeLevel(uint levelOffset, uint3 probes, uint angularCount, float3 position,
                         float3 direction, float probeSpacing) {
    // Probe-index space: probe centres sit at (i + 0.5) * spacing.
    const float3 index = position / probeSpacing - float3(0.5, 0.5, 0.5);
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
    const uint directions = 6u * angularCount * angularCount;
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
                        result += w * cascadeBuffer[levelOffset + probe * directions + texel];
                    }
                }
            }
        }
    }
    return result;
}

[numthreads(64, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const CascadeBlock3D block = cascadeBlock[0];
    const uint mode = block.levelInfo.y;
    const uint3 probes = uint3(block.levelInfo.z, block.levelInfo.w, block.levelInfo2.x);
    const uint angularCount = block.levelInfo2.y;
    const uint directions = 6u * angularCount * angularCount;
    const uint items = probes.x * probes.y * probes.z * directions;
    if (dispatchId.x >= items) {
        return;
    }
    // Flat invocation index -> (probe, cube-map texel), matching the CPU layout
    // `(probe * directions) + (face * Q + ty) * Q + tx`.
    const uint texel = dispatchId.x % directions;
    const uint probe = dispatchId.x / directions;
    const uint3 probeIndex = uint3(probe % probes.x, (probe / probes.x) % probes.y,
                                   probe / (probes.x * probes.y));
    const float3 position = (float3(probeIndex) + float3(0.5, 0.5, 0.5)) * block.rangeInfo.z;
    const uint face = texel / (angularCount * angularCount);
    const uint within = texel % (angularCount * angularCount);
    const float2 texelUv = float2((float(within % angularCount) + 0.5) / float(angularCount),
                                  (float(within / angularCount) + 0.5) / float(angularCount));
    const float3 direction = iblFaceDirection(face, texelUv);
    const uint3 fieldSize = uint3(block.fieldInfo.x, block.fieldInfo.y, block.fieldInfo.z);
    float4 interval;
    if (mode == 0u) {
        interval = traceVolumeInterval(position, direction, block.rangeInfo.x,
                                       block.rangeInfo.y, block.fieldInfo.w,
                                       block.fieldInfo2.x, fieldSize);
    } else {
        // The shift: the previous level's interval at one span further along the ray. The ladder
        // doubles the span per level, so the previous span is half of this one.
        const float shift = block.rangeInfo.y * 0.5;
        interval = sampleVolumeLevel(block.levelInfo2.w, block.previousInfo.xyz,
                                     block.previousInfo.w,
                                     position + direction * shift, direction,
                                     block.rangeInfo.w);
    }
    cascadeBuffer[block.levelInfo2.z + dispatchId.x] = interval;
}
