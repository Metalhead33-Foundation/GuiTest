// Bounded disc depth-of-field, mirroring `Gfx::dofPixel`.
[[vk::binding(0, 0)]] Texture2D<float4> sceneColour : register(t0);
[[vk::binding(1, 0)]] Texture2D<float> sceneDepth : register(t1);
[[vk::binding(0, 1)]] SamplerState dofSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer DofConstants : register(b0) {
    float4 lens;      // x focusDistance, y aperture, z focalLength, w maxCoC
    float4 texelSize; // x/y one texel, z flipV, w maxSamples
    float4 depthParams; // x near, y far, z/w reserved
};

struct VsOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float circleOfConfusion(float depth) {
    if (!(depth > 0.0) || !(lens.x > 0.0)) return 0.0;
    const float focal = max(lens.z, 1e-4);
    const float aperture = max(lens.y, 1e-6);
    const float denominator = aperture * max(lens.x - focal, 1e-4);
    const float coc = abs(depth - lens.x) / depth * focal * focal / denominator;
    return min(coc, max(lens.w, 0.0));
}

float linearDepth(float windowDepth) {
    const float nearPlane = max(depthParams.x, 1e-4);
    const float farPlane = max(depthParams.y, nearPlane + 1e-4);
    return nearPlane * farPlane / max(farPlane - windowDepth * (farPlane - nearPlane), 1e-4);
}

float4 main(VsOutput input) : SV_Target {
    const float2 uv = texelSize.z > 0.5 ? float2(input.uv.x, 1.0 - input.uv.y) : input.uv;
    const float3 centre = sceneColour.SampleLevel(dofSampler, uv, 0).rgb;
    const float depth = linearDepth(sceneDepth.SampleLevel(dofSampler, uv, 0));
    const float radius = circleOfConfusion(depth);
    if (radius <= 1e-3) return float4(centre, 1.0);
    const int taps = clamp(int(texelSize.w + 0.5), 1, 32);
    const float goldenAngle = 2.39996323;
    float3 sum = centre;
    float weightSum = 1.0;
    for (int i = 0; i < taps; ++i) {
        const float r = radius * sqrt((float(i) + 0.5) / float(taps));
        const float angle = float(i) * goldenAngle;
        const float2 offset = float2(cos(angle), sin(angle)) * r;
        const float2 sampleUv = clamp(uv + offset * texelSize.xy, float2(0.0, 0.0), float2(1.0, 1.0));
        sum += sceneColour.SampleLevel(dofSampler, sampleUv, 0).rgb;
        weightSum += 1.0;
    }
    return float4(sum / weightSum, 1.0);
}
