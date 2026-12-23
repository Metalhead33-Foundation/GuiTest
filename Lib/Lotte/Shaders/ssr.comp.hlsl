// Bounded screen-space reflection, mirroring `Lotte::Gfx::marchScreenSpaceReflection`.
// The pass writes the reflected scene colour (alpha 1 on a hit, 0 when the entry colour is the
// fallback); there is no hardware ray tracing.
//
// `sceneColour`/`sceneDepth`/`sceneNormal` are the opaque scene the ray is tested against. The
// optional `surfaceNormal`/`surfaceDepth` pair (an alpha surface drawn beforehand, e.g.
// `WaterPass::recordSurface`) supplies the entry point where it lies in front of the opaque scene:
// the trace then starts at that surface's world position and normal while the hits are still
// tested against the opaque depth, so a water reflection can hit the geometry above the waterline
// without self-intersecting the water itself. A 1x1 depth-1 fallback means "no surface".
//
// `depthHierarchy` (slot 5, `Gfx::DepthHierarchyPass`) is the nearest-depth Hi-Z chain: when
// `hierarchyInfo.y > 0.5` the ray is traced through it (`traceHierarchy`), skipping the tiles it
// passes in front of; otherwise the bounded uniform-step march below runs unchanged.
[[vk::binding(0, 0)]] Texture2D<float4> sceneColour : register(t0);
[[vk::binding(1, 0)]] Texture2D<float> sceneDepth : register(t1);
[[vk::binding(2, 0)]] Texture2D<float4> sceneNormal : register(t2);
[[vk::binding(3, 0)]] Texture2D<float4> surfaceNormal : register(t3);
[[vk::binding(4, 0)]] Texture2D<float> surfaceDepth : register(t4);
[[vk::binding(5, 0)]] Texture2D<float> depthHierarchy : register(t5);
[[vk::binding(0, 1)]] SamplerState ssrSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer SsrConstants : register(b0) {
    column_major float4x4 inverseViewProjection;
    column_major float4x4 viewProjection;
    float4 cameraPosition;
    float4 parameters;    // x step length, y hit tolerance, z thickness, w max steps
    float4 texelSize;     // x/y one texel, z y-flip, w max distance
    float4 hierarchyInfo; // x level count, y 1 = traverse the Hi-Z chain, z/w reserved
};

[[vk::binding(0, 4)]] RWTexture2D<float4> destinationImage : register(u0);

float2 sampleUvOf(float2 topLeftUv) {
    return texelSize.z > 0.5 ? float2(topLeftUv.x, 1.0 - topLeftUv.y) : topLeftUv;
}

// Unprojects a top-left uv + depth into world space. `inverseViewProjection` is the (un-mirrored)
// canonical view-projection (`Gfx::Camera::canonicalViewProjection`): a backend-mirrored matrix
// would flip the reconstruction on a y-down backend.
float3 worldAt(float2 topLeftUv, float depth) {
    const float2 ndc = float2(topLeftUv.x * 2.0 - 1.0, 1.0 - topLeftUv.y * 2.0);
    const float4 clip = float4(ndc, depth, 1.0);
    const float4 world = mul(inverseViewProjection, clip);
    return world.xyz / max(world.w, 1e-6);
}

// World distance at which the clipped ray leaves its current tile of one mip level. Mirrors
// `cellExitDistance` in `LteReflection.cpp`: the boundary an axis crosses solves
// `origin + slope * d = k (origin.w + slope.w * d)`, and the sign of the motion in that axis is
// the sign of `slope.x * origin.w - origin.x * slope.w`.
float cellExitDistance(float4 origin, float4 slope, float distance, uint tilesX, uint tilesY) {
    const float4 clip = origin + slope * distance;
    if (!(clip.w > 1e-5) || tilesX == 0u || tilesY == 0u) {
        return -1.0;
    }
    const float2 uv = float2(clip.x / clip.w * 0.5 + 0.5, 0.5 - clip.y / clip.w * 0.5);
    const float dNdcX = slope.x * origin.w - origin.x * slope.w;
    const float dNdcY = slope.y * origin.w - origin.y * slope.w;
    float exit = 1e30;
    if (abs(dNdcX) > 1e-12) {
        const float cell = min(floor(uv.x * float(tilesX)), float(tilesX - 1u));
        const float edge = (dNdcX > 0.0 ? cell + 1.0 : cell) / float(tilesX);
        const float ndc = edge * 2.0 - 1.0;
        const float denominator = slope.x - ndc * slope.w;
        if (abs(denominator) > 1e-12) {
            const float crossed = (ndc * origin.w - origin.x) / denominator;
            if (crossed > distance) {
                exit = min(exit, crossed);
            }
        }
    }
    if (abs(dNdcY) > 1e-12) {
        // uv.y grows as ndc.y shrinks: a positive ndc.y derivative leaves through the top edge.
        const float cell = min(floor(uv.y * float(tilesY)), float(tilesY - 1u));
        const float edge = (dNdcY > 0.0 ? cell : cell + 1.0) / float(tilesY);
        const float ndc = 1.0 - edge * 2.0;
        const float denominator = slope.y - ndc * slope.w;
        if (abs(denominator) > 1e-12) {
            const float crossed = (ndc * origin.w - origin.y) / denominator;
            if (crossed > distance) {
                exit = min(exit, crossed);
            }
        }
    }
    return exit < 1e29 ? exit : -1.0;
}

// The texel a top-left uv addresses in the hierarchy chain. The chain is written in the depth
// image's own texel rows (`DepthHierarchyPass` copies level 0 texel for texel), which run y-up on
// OpenGL (`texelSize.z > 0.5`): the lookup goes through `sampleUvOf` like the sampled reads do, so
// the hierarchy texel is the depth texel the sampled march would read at the same uv.
int3 hierarchyTexel(float2 topLeftUv, uint2 size, uint level) {
    const float2 sampleUv = sampleUvOf(topLeftUv);
    const uint2 texel = min(uint2(sampleUv * float2(size)), size - 1u);
    return int3(int(texel.x), int(texel.y), int(level));
}

// The Hi-Z traversal: mirrors `marchHierarchy` in `LteReflection.cpp` - the bounded march with
// the empty tiles of the nearest-depth chain skipped. Returns true on a hit.
bool traceHierarchy(float3 entryWorld, float3 direction, float stepLength, float hitTolerance,
    float thickness, uint steps, float maxDistance, uint baseWidth, uint baseHeight,
    uint maxLevel, out float2 hitUv) {
    hitUv = float2(0.0, 0.0);
    const float4 origin = mul(viewProjection, float4(entryWorld, 1.0));
    const float4 slope = mul(viewProjection, float4(direction, 0.0));
    const uint2 baseSize = max(uint2(baseWidth, baseHeight), uint2(1u, 1u));
    float distance = min(stepLength, maxDistance);
    for (uint step = 0u; step < steps; ++step) {
        const float4 clip = origin + slope * distance;
        if (!(clip.w > 1e-5)) {
            return false;
        }
        const float2 uv = float2(clip.x / clip.w * 0.5 + 0.5, 0.5 - clip.y / clip.w * 0.5);
        if (any(uv < float2(0.0, 0.0)) || any(uv > float2(1.0, 1.0))) {
            return false;
        }
        const float rayDepth = clip.z / clip.w;
        // Level 0 of the chain is the depth image, so the hit criterion is the bounded march's.
        const float scene = depthHierarchy.Load(hierarchyTexel(uv, baseSize, 0u));
        if (scene < 0.999999 && rayDepth >= scene - hitTolerance && rayDepth <= scene + thickness) {
            hitUv = uv;
            return true;
        }
        if (distance >= maxDistance) {
            return false;
        }
        // Skip the coarsest tile the ray passes in front of for the whole crossing: a hit needs
        // the ray within `hitTolerance` of a depth in the tile, and every depth in the tile is
        // at least its nearest value - the depth is monotone, so the two ends of the crossing
        // bracket it.
        float advance = stepLength;
        for (int level = int(maxLevel); level >= 1; --level) {
            const uint tilesX = max(1u, baseWidth >> uint(level));
            const uint tilesY = max(1u, baseHeight >> uint(level));
            const float tileNearest = depthHierarchy.Load(
                hierarchyTexel(uv, uint2(tilesX, tilesY), uint(level)));
            if (!(rayDepth < tileNearest - hitTolerance)) {
                continue;
            }
            const float exit = cellExitDistance(origin, slope, distance, tilesX, tilesY);
            if (!(exit > distance)) {
                continue;
            }
            const float clampedExit = min(exit, maxDistance);
            const float4 exitClip = origin + slope * clampedExit;
            if (!(exitClip.w > 1e-5)) {
                continue;
            }
            if (exitClip.z / exitClip.w < tileNearest - hitTolerance) {
                advance = max(advance, clampedExit - distance);
                break;
            }
        }
        distance = min(distance + advance, maxDistance);
    }
    return false;
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const uint2 targetSize = uint2(round(1.0 / max(texelSize.xy, float2(1e-6, 1e-6))));
    if (pixel.x >= targetSize.x || pixel.y >= targetSize.y) {
        return;
    }
    const float2 uv0 = float2((pixel.x + 0.5) * texelSize.x, 1.0 - (pixel.y + 0.5) * texelSize.y);
    const float2 entryUv = texelSize.z > 0.5 ? uv0 : float2(uv0.x, 1.0 - uv0.y);
    const float opaqueDepth = sceneDepth.SampleLevel(ssrSampler, sampleUvOf(entryUv), 0);
    const float surface = surfaceDepth.SampleLevel(ssrSampler, sampleUvOf(entryUv), 0);
    const bool surfaceEntry = surface < opaqueDepth;
    const float entryDepth = surfaceEntry ? surface : opaqueDepth;
    const float3 entry = sceneColour.SampleLevel(ssrSampler, sampleUvOf(entryUv), 0).rgb;
    if (entryDepth >= 0.999999) {
        destinationImage[pixel] = float4(entry, 0.0); return;
    }
    const float4 normalSample = surfaceEntry
        ? surfaceNormal.SampleLevel(ssrSampler, sampleUvOf(entryUv), 0)
        : sceneNormal.SampleLevel(ssrSampler, sampleUvOf(entryUv), 0);
    const float3 rawNormal = normalSample.rgb * 2.0 - 1.0;
    const float3 normal = dot(rawNormal, rawNormal) > 1e-6
        ? normalize(rawNormal) : float3(0.0, 1.0, 0.0);
    const float3 world = worldAt(entryUv, entryDepth);
    const float3 view = normalize(cameraPosition.xyz - world);
    const float3 direction = normalize(reflect(-view, normal));

    const float stepLength = max(parameters.x, 1e-4);
    const float hitTolerance = max(parameters.y, 0.0);
    const float thickness = max(parameters.z, 0.0);
    const uint steps = uint(clamp(parameters.w, 1.0, 64.0));
    const float maxDistance = max(texelSize.w, stepLength);

    // Hi-Z traversal when a chain is bound (`ScreenSpaceReflectionPass::record`), otherwise the
    // bounded march below.
    if (hierarchyInfo.y > 0.5 && hierarchyInfo.x >= 1.0) {
        uint baseWidth = 0u;
        uint baseHeight = 0u;
        depthHierarchy.GetDimensions(baseWidth, baseHeight);
        const uint maxLevel = uint(hierarchyInfo.x) > 1u ? uint(hierarchyInfo.x) - 1u : 0u;
        float2 hitUv;
        if (traceHierarchy(world, direction, stepLength, hitTolerance, thickness, steps,
                maxDistance, baseWidth, baseHeight, maxLevel, hitUv)) {
            destinationImage[pixel] = float4(
                sceneColour.SampleLevel(ssrSampler, sampleUvOf(hitUv), 0).rgb, 1.0);
            return;
        }
        destinationImage[pixel] = float4(entry, 0.0);
        return;
    }
    [loop] for (uint step = 1; step <= steps; ++step) {
        const float distance = min(stepLength * float(step), maxDistance);
        if (step > 1 && stepLength * float(step - 1) >= maxDistance) {
            break;
        }
        const float4 clip = mul(viewProjection, float4(world + direction * distance, 1.0));
        if (clip.w <= 1e-5) {
            break;
        }
        const float3 ndc = clip.xyz / clip.w;
        const float2 uv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
        if (any(uv < float2(0.0, 0.0)) || any(uv > float2(1.0, 1.0))) {
            break;
        }
        const float rayDepth = ndc.z;
        const float scene = sceneDepth.SampleLevel(ssrSampler, sampleUvOf(uv), 0);
        if (scene < 0.999999 && rayDepth >= scene - hitTolerance &&
            rayDepth <= scene + thickness) {
            destinationImage[pixel] = float4(sceneColour.SampleLevel(ssrSampler, sampleUvOf(uv), 0).rgb, 1.0); return;
        }
    }
    destinationImage[pixel] = float4(entry, 0.0);
}
