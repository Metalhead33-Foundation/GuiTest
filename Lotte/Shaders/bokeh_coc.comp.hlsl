// Signed near/far circle-of-confusion split, the GPU twin of `bokehCocSplit`.
//
// The destination is an RGBA16F image with the near weight in `r` and the far weight in `g`; the
// two ramps are disjoint around the in-focus band, and a window depth of one maps to the far ramp.
[[vk::binding(0, 0)]] Texture2D<float> sceneDepth : register(t0);
[[vk::binding(0, 1)]] SamplerState bokehSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer BokehConstants : register(b0) {
    float4 lens;          // x focusDistance, y focusRange, z aperture, w focalLength
    float4 cocLimits;     // x maxCoC, y maxSamples, z shape, w rotationDegrees
    float4 karis;         // x exponent, y bias, z nearField, w farField
    float4 fill;          // x fillRadius, y blurRadius, z mode, w direction
    float4 fieldAndDepth; // x field, y nearPlane, z farPlane, w skyAtInfinity
    float4 targetRect;    // x/y one destination texel, z/w destination size
};

[[vk::binding(0, 4)]] RWTexture2D<float4> destinationImage : register(u0);

float linearDepth(float windowDepth) {
    const float nearPlane = max(fieldAndDepth.y, 1e-4);
    const float farPlane = max(fieldAndDepth.z, nearPlane + 1e-4);
    return nearPlane * farPlane / max(farPlane - windowDepth * (farPlane - nearPlane), 1e-4);
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const uint2 targetSize = uint2(targetRect.z + 0.5, targetRect.w + 0.5);
    if (pixel.x >= targetSize.x || pixel.y >= targetSize.y) {
        return;
    }
    const float2 uv = (float2(pixel) + 0.5) * targetRect.xy;
    const float windowDepth = sceneDepth.SampleLevel(bokehSampler, uv, 0);
    float nearWeight = 0.0;
    float farWeight = 0.0;
    if (windowDepth >= 0.999999) {
        // A window depth of one is the far plane: the sky sits at infinity.
        farWeight = fieldAndDepth.w > 0.5 ? 1.0 : 0.0;
    } else {
        const float depth = linearDepth(windowDepth);
        const float focus = max(lens.x, 0.0);
        const float range = max(lens.y, 0.0);
        if (range <= 1e-6) {
            nearWeight = depth < focus ? 1.0 : 0.0;
            farWeight = depth > focus ? 1.0 : 0.0;
        } else {
            nearWeight = saturate((focus - depth) / range);
            farWeight = saturate((depth - focus) / range);
        }
    }
    destinationImage[pixel] = float4(nearWeight, farWeight, 0.0, 1.0);
}
