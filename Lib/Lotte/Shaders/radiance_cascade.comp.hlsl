// The 2D radiance-cascade build (`Gfx::RadianceCascadePass`, `GFX/LteRadianceCascades.hpp`).
//
// One dispatch per cascade. Mode 0 traces cascade 0: each invocation is one (probe, direction)
// interval, marched over `[rangeStart, rangeStart + span]` through the 2D flatland field (one
// `float4` per cell: emission rgb, opacity in `a`). Mode 1 derives a coarser cascade from the
// level before it: the paper's shift `L[a+x, b+x](p, w) = L[a, b](p + x w, w)` - sample the
// previous level at `p + span_{i-1} * w` with the same direction, bilinearly in space and
// linearly in angle, which is the counterpart of `Gfx::sampleRadianceCascade` on the CPU.
//
// Intervals are `float4(radiance.rgb, transmittance)`; the levels share one buffer, the block
// carries both offsets. Nothing here is executed by the test suite - `[gi][cascades]` pins the
// CPU reference the two modes transcribe and the recorded dispatches.

struct CascadeBlock {
    uint4 levelInfo;    // x level index, y mode (0 trace, 1 merge), z probesX, w probesY
    uint4 angularInfo;  // x angularCount, y previous angularCount, z result offset, w previous offset
    float4 rangeInfo;   // x rangeStart, y span, z probeSpacing, w previous probeSpacing
    uint4 previousInfo; // x previous probesX, y previous probesY, z field width, w field height
    float4 fieldInfo;   // x field cell size, y trace steps, z/w reserved
};

[[vk::binding(0, 3)]] RWStructuredBuffer<float4> cascadeBuffer : register(u0);
[[vk::binding(1, 3)]] StructuredBuffer<float4> fieldBuffer : register(t1);
[[vk::binding(2, 3)]] StructuredBuffer<CascadeBlock> cascadeBlock : register(t2);

static const float kTwoPi = 6.283185307179586;

// Nearest-cell emission/opacity at a world position; outside the field is vacuum.
float4 flatlandCell(float2 position, float cellSize, uint2 fieldSize) {
    const float2 cell = floor(position / cellSize);
    if (cell.x < 0.0 || cell.y < 0.0
        || cell.x >= float(fieldSize.x) || cell.y >= float(fieldSize.y)) {
        return float4(0.0, 0.0, 0.0, 0.0);
    }
    return fieldBuffer[uint(cell.y) * fieldSize.x + uint(cell.x)];
}

// `Gfx::traceRadianceInterval`: midpoint march, emission in front of each cell's occlusion.
float4 traceInterval(float2 origin, float2 direction, float rangeStart, float span, float steps,
                     float cellSize, uint2 fieldSize) {
    const float2 unit = normalize(direction);
    const float step = span / max(steps, 1.0);
    float3 radiance = float3(0.0, 0.0, 0.0);
    float transmittance = 1.0;
    for (uint index = 0u; index < uint(steps); ++index) {
        const float distance = rangeStart + (float(index) + 0.5) * step;
        const float4 cell = flatlandCell(origin + unit * distance, cellSize, fieldSize);
        radiance += transmittance * max(cell.rgb, 0.0);
        transmittance *= 1.0 - saturate(cell.a);
        if (!(transmittance > 0.0)) {
            transmittance = 0.0;
            break;
        }
    }
    return float4(radiance, transmittance);
}

// `Gfx::sampleRadianceCascade` on one level slice of the shared buffer.
float4 samplePrevious(uint levelOffset, uint2 probes, uint angularCount, float2 position,
                      float angle, float probeSpacing) {
    const float2 index = position / probeSpacing - float2(0.5, 0.5);
    const float clampedX = clamp(index.x, 0.0, float(probes.x - 1u));
    const float clampedY = clamp(index.y, 0.0, float(probes.y - 1u));
    const uint x0 = uint(clampedX);
    const uint y0 = uint(clampedY);
    const uint x1 = min(x0 + 1u, probes.x - 1u);
    const uint y1 = min(y0 + 1u, probes.y - 1u);
    const float tx = clampedX - float(x0);
    const float ty = clampedY - float(y0);
    float wrapped = fmod(angle, kTwoPi);
    if (wrapped < 0.0) {
        wrapped += kTwoPi;
    }
    const float directionIndex = wrapped / kTwoPi * float(angularCount);
    const uint k0 = uint(floor(directionIndex)) % angularCount;
    const uint k1 = (k0 + 1u) % angularCount;
    const float tk = directionIndex - floor(directionIndex);
    const uint xs[2] = { x0, x1 };
    const uint ys[2] = { y0, y1 };
    const uint ks[2] = { k0, k1 };
    const float fx[2] = { 1.0 - tx, tx };
    const float fy[2] = { 1.0 - ty, ty };
    const float fk[2] = { 1.0 - tk, tk };
    float4 result = float4(0.0, 0.0, 0.0, 0.0);
    for (uint i = 0u; i < 2u; ++i) {
        for (uint j = 0u; j < 2u; ++j) {
            for (uint k = 0u; k < 2u; ++k) {
                const uint source = levelOffset
                    + (ys[j] * probes.x + xs[i]) * angularCount + ks[k];
                result += (fx[i] * fy[j] * fk[k]) * cascadeBuffer[source];
            }
        }
    }
    return result;
}

[numthreads(64, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const CascadeBlock block = cascadeBlock[0];
    const uint mode = block.levelInfo.y;
    const uint2 probes = block.levelInfo.zw;
    const uint angularCount = block.angularInfo.x;
    const uint items = probes.x * probes.y * angularCount;
    if (dispatchId.x >= items) {
        return;
    }
    // Probe index and direction from the flat invocation index, matching the CPU layout
    // `((y * probesX + x) * angularCount + k)`.
    const uint direction = dispatchId.x % angularCount;
    const uint probe = dispatchId.x / angularCount;
    const uint2 probeIndex = uint2(probe % probes.x, probe / probes.x);
    const float2 position = (float2(probeIndex) + float2(0.5, 0.5)) * block.rangeInfo.z;
    const float angle = kTwoPi * float(direction) / float(angularCount);
    const float2 directionVector = float2(cos(angle), sin(angle));
    float4 interval;
    if (mode == 0u) {
        interval = traceInterval(position, directionVector, block.rangeInfo.x,
                                 block.rangeInfo.y, block.fieldInfo.y, block.fieldInfo.x,
                                 block.previousInfo.zw);
    } else {
        // The shift: the previous level's interval at one span further along the ray. The ladder
        // doubles the span per level, so the previous span is half of this one.
        const float shift = block.rangeInfo.y * 0.5;
        interval = samplePrevious(block.angularInfo.w, block.previousInfo.xy,
                                  block.angularInfo.y,
                                  position + directionVector * shift, angle,
                                  block.rangeInfo.w);
    }
    cascadeBuffer[block.angularInfo.z + dispatchId.x] = interval;
}
