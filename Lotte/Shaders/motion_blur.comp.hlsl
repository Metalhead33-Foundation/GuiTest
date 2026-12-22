// Bounded per-pixel motion blur, mirroring `Gfx::motionBlurPixel`.
[[vk::binding(0, 0)]] Texture2D<float4> sceneColour : register(t0);
[[vk::binding(1, 0)]] Texture2D<float4> velocityTexture : register(t1);
[[vk::binding(0, 1)]] SamplerState blurSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer MotionBlurConstants : register(b0) {
    float4 parameters; // x scale, y maxVelocityPixels, z samples, w flipV
    float4 texelSize;  // x/y one texel, z/w reserved
};

[[vk::binding(0, 4)]] RWTexture2D<float4> destinationImage : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const uint2 targetSize = uint2(round(1.0 / max(texelSize.xy, float2(1e-6, 1e-6))));
    if (pixel.x >= targetSize.x || pixel.y >= targetSize.y) {
        return;
    }
    const float2 uv0 = float2((pixel.x + 0.5) * texelSize.x, 1.0 - (pixel.y + 0.5) * texelSize.y);
    const float2 uv = parameters.w > 0.5 ? float2(uv0.x, 1.0 - uv0.y) : uv0;
    float2 velocity = velocityTexture.SampleLevel(blurSampler, uv, 0).xy * parameters.x;
    float2 pixelVelocity = velocity / max(texelSize.xy, float2(1e-6, 1e-6));
    const float maxPixels = max(parameters.y, 0.0);
    const float pixelLength = length(pixelVelocity);
    if (pixelLength > maxPixels && pixelLength > 1e-6) {
        pixelVelocity *= maxPixels / pixelLength;
    }
    velocity = pixelVelocity * texelSize.xy;
    if (dot(velocity, velocity) <= 1e-10) {
        destinationImage[pixel] = float4(sceneColour.SampleLevel(blurSampler, uv, 0).rgb, 1.0);
        return;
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
    destinationImage[pixel] = float4(sum / float(taps), 1.0);
}
