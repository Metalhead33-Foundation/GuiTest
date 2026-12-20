// Temporal anti-aliasing: clamp the reprojected previous colour to the current 3x3 neighbourhood
// and blend it with the current HDR colour. The CPU twin is `Lotte::Gfx::resolveTemporal`.
[[vk::binding(0, 0)]] Texture2D<float4> currentColor : register(t0);
[[vk::binding(1, 0)]] Texture2D<float4> historyColor : register(t1);
[[vk::binding(2, 0)]] Texture2D<float> sceneDepth : register(t2);
[[vk::binding(0, 1)]] SamplerState taaSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer TaaConstants : register(b0) {
    column_major float4x4 inverseViewProjection;
    column_major float4x4 previousViewProjection;
    float4 parameters; // x history weight, y reset
    float4 texelSize;  // x/y one texel, z y-flip flag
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
    // `texelSize.z` is the y-up flag: on a y-down backend the fullscreen triangle's attribute uv
    // counts up from the bottom, so it is flipped into the top-left uv `worldAt` and `sampleUvOf`
    // expect.
    const float2 topLeftUv = texelSize.z > 0.5 ? uv0 : float2(uv0.x, 1.0 - uv0.y);
    const float2 sampleUv = sampleUvOf(topLeftUv);
    const float3 current = currentColor.SampleLevel(taaSampler, sampleUv, 0).rgb;
    if (parameters.y > 0.5) {
        destinationImage[pixel] = float4(current, 1.0);
        return;
    }

    float3 minimum = current;
    float3 maximum = current;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            const float3 sample = currentColor.SampleLevel(taaSampler,
                sampleUv + float2(float(x), float(y)) * texelSize.xy, 0).rgb;
            minimum = min(minimum, sample);
            maximum = max(maximum, sample);
        }
    }

    const float depth = sceneDepth.SampleLevel(taaSampler, sampleUv, 0);
    float3 history = current;
    if (depth < 1.0) {
        const float3 world = worldAt(topLeftUv, depth);
        const float4 previousClip = mul(previousViewProjection, float4(world, 1.0));
        if (previousClip.w > 1e-5) {
            const float3 ndc = previousClip.xyz / previousClip.w;
            const float2 previousUv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
            if (all(previousUv >= float2(0.0, 0.0)) && all(previousUv <= float2(1.0, 1.0))) {
                history = historyColor.SampleLevel(taaSampler, sampleUvOf(previousUv), 0).rgb;
            }
        }
    }

    const float3 clamped = clamp(history, minimum, maximum);
    const float weight = clamp(parameters.x, 0.0, 0.98);
    destinationImage[pixel] = float4(lerp(current, clamped, weight), 1.0);
}
