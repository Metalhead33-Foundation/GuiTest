// Bounded screen-space reflection, mirroring `Lotte::Gfx::marchScreenSpaceReflection`.
// The pass writes the reflected scene colour (alpha 1 on a hit, 0 when the entry colour is the
// fallback); there is no hardware ray tracing.
[[vk::binding(0, 0)]] Texture2D<float4> sceneColour : register(t0);
[[vk::binding(1, 0)]] Texture2D<float> sceneDepth : register(t1);
[[vk::binding(2, 0)]] Texture2D<float4> sceneNormal : register(t2);
[[vk::binding(0, 1)]] SamplerState ssrSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer SsrConstants : register(b0) {
    column_major float4x4 inverseViewProjection;
    column_major float4x4 viewProjection;
    float4 cameraPosition;
    float4 parameters; // x step length, y hit tolerance, z thickness, w max steps
    float4 texelSize;  // x/y one texel, z y-flip, w max distance
};

struct VsOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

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

float4 main(VsOutput input) : SV_Target {
    const float2 entryUv = texelSize.z > 0.5 ? input.uv : float2(input.uv.x, 1.0 - input.uv.y);
    const float entryDepth = sceneDepth.SampleLevel(ssrSampler, sampleUvOf(entryUv), 0);
    const float3 entry = sceneColour.SampleLevel(ssrSampler, sampleUvOf(entryUv), 0).rgb;
    if (entryDepth >= 0.999999) {
        return float4(entry, 0.0);
    }
    const float4 normalSample = sceneNormal.SampleLevel(ssrSampler, sampleUvOf(entryUv), 0);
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
            return float4(sceneColour.SampleLevel(ssrSampler, sampleUvOf(uv), 0).rgb, 1.0);
        }
    }
    return float4(entry, 0.0);
}
