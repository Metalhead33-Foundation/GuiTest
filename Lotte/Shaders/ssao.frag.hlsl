// Depth-only SSAO. The pass reconstructs world positions from the scene's depth attachment; it
// deliberately avoids a normal G-buffer, so it can be inserted before the forward HDR resolve
// without changing the shading architecture. The output is the AO-modulated linear scene colour.
[[vk::binding(0, 0)]] Texture2D<float4> sceneColour : register(t0);
[[vk::binding(1, 0)]] Texture2D<float> sceneDepth : register(t1);
[[vk::binding(2, 0)]] Texture2D<float4> sceneNormal : register(t2);
[[vk::binding(0, 1)]] SamplerState aoSampler : register(s0);

[[vk::binding(0, 0)]] cbuffer AoConstants : register(b0) {
    column_major float4x4 inverseViewProjection;
    float4 parameters; // x radius, y strength, z bias, w sample count
    float4 texelSize;  // x/y one texel, z y-flip, w unused
};

struct VsOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float3 worldAt(float2 topLeftUv, float depth) {
    const float2 ndc = float2(topLeftUv.x * 2.0 - 1.0, 1.0 - topLeftUv.y * 2.0);
    const float4 clip = float4(ndc, depth, 1.0);
    const float4 world = mul(inverseViewProjection, clip);
    return world.xyz / max(world.w, 1e-6);
}

float4 main(VsOutput input) : SV_Target {
    const float2 sampleUv = texelSize.z > 0.5
        ? float2(input.uv.x, 1.0 - input.uv.y) : input.uv;
    const float centreDepth = sceneDepth.SampleLevel(aoSampler, sampleUv, 0);
    if (centreDepth >= 0.999999) {
        return float4(sceneColour.SampleLevel(aoSampler, sampleUv, 0).rgb, 1.0);
    }
    const float3 centreWorld = worldAt(input.uv, centreDepth);
    const float4 normalSample = sceneNormal.SampleLevel(aoSampler, sampleUv, 0);
    const float3 rawNormal = normalSample.rgb * 2.0 - 1.0;
    const float3 centreNormal = dot(rawNormal, rawNormal) > 1e-6
        ? normalize(rawNormal) : float3(0.0, 1.0, 0.0);

    // A low-discrepancy spiral in screen space. Twelve taps is the cheapest setting that does not
    // turn a straight wall into a visible grid of bands.
    static const float2 offsets[12] = {
        float2(0.31, 0.12), float2(-0.28, 0.33), float2(0.41, -0.23),
        float2(-0.47, -0.11), float2(0.16, 0.49), float2(-0.09, -0.52),
        float2(0.61, 0.27), float2(-0.58, 0.39), float2(0.73, -0.31),
        float2(-0.71, -0.38), float2(0.24, 0.78), float2(-0.34, -0.76)
    };
    const float radius = max(parameters.x, 1.0f);
    const uint sampleCount = uint(clamp(parameters.w, 1.0, 12.0));
    float occlusion = 0.0;
    [loop] for (uint sampleIndex = 0; sampleIndex < sampleCount; ++sampleIndex) {
        const float2 offset = offsets[sampleIndex] * texelSize.xy * radius;
        const float2 neighbourTopLeft = input.uv + offset;
        if (any(neighbourTopLeft < float2(0.0, 0.0)) || any(neighbourTopLeft > float2(1.0, 1.0))) {
            continue;
        }
        const float2 neighbourSampleUv = texelSize.z > 0.5
            ? float2(neighbourTopLeft.x, 1.0 - neighbourTopLeft.y) : neighbourTopLeft;
        const float neighbourDepth = sceneDepth.SampleLevel(aoSampler, neighbourSampleUv, 0);
        if (neighbourDepth >= centreDepth - parameters.z) {
            continue;
        }
        const float3 neighbourWorld = worldAt(neighbourTopLeft, neighbourDepth);
        const float3 toNeighbour = neighbourWorld - centreWorld;
        const float distance = length(toNeighbour);
        // Normal-oriented hemisphere test: an occluder has to sit in front of the tangent plane
        // (the same side as the surface normal). Depth-only AO darkened flat walls and columns
        // where a grazing neighbour was on the wrong side of the plane; the G-buffer normal
        // removes that halo and keeps the contact shadow only where geometry actually covers it.
        const float hemisphere = saturate(dot(centreNormal,
            toNeighbour / max(distance, 1e-5)));
        const float falloff = saturate(1.0 - distance / max(radius * 0.035, 0.01));
        occlusion += hemisphere * falloff;
    }
    const float ao = saturate(1.0 - parameters.y * occlusion / float(sampleCount));
    const float3 colour = sceneColour.SampleLevel(aoSampler, sampleUv, 0).rgb;
    // AO mostly attenuates the indirect term; applying 60% of it to the whole radiance keeps the
    // contact shadows readable without painting dark halos under direct light.
    return float4(colour * lerp(1.0, ao, 0.60), 1.0);
}
