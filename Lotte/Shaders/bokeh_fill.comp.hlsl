// Separable circle-of-confusion dilation: the GPU twin of `bokehFill`.
//
// One step dilates one axis. `fill.z` selects the filter (0 max, 1 box) and `fill.w` the axis
// (0 horizontal, 1 vertical); the radius is `fill.x` for the max step and `fill.y` for the box.
[[vk::binding(0, 0)]] Texture2D<float4> cocTexture : register(t0);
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

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const uint2 targetSize = uint2(targetRect.z + 0.5, targetRect.w + 0.5);
    if (pixel.x >= targetSize.x || pixel.y >= targetSize.y) {
        return;
    }
    const float2 uv = (float2(pixel) + 0.5) * targetRect.xy;
    const bool box = fill.z > 0.5;
    const int radius = (int)clamp(box ? fill.y : fill.x, 0.0, 24.0);
    const float2 axis = fill.w > 0.5 ? float2(0.0, targetRect.y) : float2(targetRect.x, 0.0);
    float2 accumulator = box ? float2(0.0, 0.0) : float2(-1.0, -1.0);
    int taps = 0;
    for (int i = -radius; i <= radius; ++i) {
        const float2 sampleUv = clamp(uv + axis * float(i), float2(0.0, 0.0), float2(1.0, 1.0));
        const float2 value = cocTexture.SampleLevel(bokehSampler, sampleUv, 0).rg;
        if (box) {
            accumulator += value;
            ++taps;
        } else {
            accumulator = max(accumulator, value);
        }
    }
    if (box) {
        accumulator /= max(float(taps), 1.0);
    }
    destinationImage[pixel] = float4(accumulator, 0.0, 1.0);
}
