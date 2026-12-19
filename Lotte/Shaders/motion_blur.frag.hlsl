// Bounded per-pixel motion blur, mirroring `Gfx::motionBlurPixel`.
[[vk::binding(0, 0)]] Texture2D<float4> sceneColour : register(t0);
[[vk::binding(1, 0)]] Texture2D<float4> velocityTexture : register(t1);
[[vk::binding(0, 1)]] SamplerState blurSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer MotionBlurConstants : register(b0) {
    float4 parameters; // x scale, y maxVelocityPixels, z samples, w flipV
    float4 texelSize;  // x/y one texel, z/w reserved
};

struct VsOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 main(VsOutput input) : SV_Target {
    const float2 uv = parameters.w > 0.5 ? float2(input.uv.x, 1.0 - input.uv.y) : input.uv;
    float2 velocity = velocityTexture.SampleLevel(blurSampler, uv, 0).xy * parameters.x;
    float2 pixelVelocity = velocity / max(texelSize.xy, float2(1e-6, 1e-6));
    const float maxPixels = max(parameters.y, 0.0);
    const float pixelLength = length(pixelVelocity);
    if (pixelLength > maxPixels && pixelLength > 1e-6) {
        pixelVelocity *= maxPixels / pixelLength;
    }
    velocity = pixelVelocity * texelSize.xy;
    if (dot(velocity, velocity) <= 1e-10) {
        return float4(sceneColour.SampleLevel(blurSampler, uv, 0).rgb, 1.0);
    }
    const int taps = clamp(int(parameters.z + 0.5), 1, 32);
    const float2 halfVelocity = velocity * 0.5;
    float3 sum = float3(0.0, 0.0, 0.0);
    for (int i = 0; i < taps; ++i) {
        const float t = taps > 1 ? float(i) / float(taps - 1) : 0.5;
        const float2 sampleUv = clamp(uv + halfVelocity * (t * 2.0 - 1.0),
            float2(0.0, 0.0), float2(1.0, 1.0));
        sum += sceneColour.SampleLevel(blurSampler, sampleUv, 0).rgb;
    }
    return float4(sum / float(taps), 1.0);
}
