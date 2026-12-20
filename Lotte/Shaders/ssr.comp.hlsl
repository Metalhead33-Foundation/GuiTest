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
[[vk::binding(0, 0)]] Texture2D<float4> sceneColour : register(t0);
[[vk::binding(1, 0)]] Texture2D<float> sceneDepth : register(t1);
[[vk::binding(2, 0)]] Texture2D<float4> sceneNormal : register(t2);
[[vk::binding(3, 0)]] Texture2D<float4> surfaceNormal : register(t3);
[[vk::binding(4, 0)]] Texture2D<float> surfaceDepth : register(t4);
[[vk::binding(0, 1)]] SamplerState ssrSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer SsrConstants : register(b0) {
    column_major float4x4 inverseViewProjection;
    column_major float4x4 viewProjection;
    float4 cameraPosition;
    float4 parameters; // x step length, y hit tolerance, z thickness, w max steps
    float4 texelSize;  // x/y one texel, z y-flip, w max distance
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
