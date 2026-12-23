// Skybox: a fullscreen triangle maps each pixel to a world-space view ray and samples a cube.
//
// The output is linear radiance, like the forward pass, so the sky participates in bloom,
// tonemapping and AA instead of being a display-referred clear colour.

[[vk::binding(0, 0)]] TextureCube<float4> skyTexture : register(t0);
[[vk::binding(1, 0)]] Texture2D<float4> atmosphereLut : register(t1);
[[vk::binding(2, 0)]] Texture3D<float4> skyViewLut : register(t2);
[[vk::binding(0, 1)]] SamplerState skySampler : register(s0);
[[vk::binding(1, 1)]] SamplerState atmosphereSampler : register(s1);
[[vk::binding(2, 1)]] SamplerState skyViewSampler : register(s2);

[[vk::binding(0, 2)]] cbuffer SkyConstants : register(b0) {
    column_major float4x4 inverseViewProjection;
    float4 skyParameters;        // x intensity, y y-up flag (1 on OpenGL, 0 on Vulkan), zw padding
    float4 atmosphereParameters; // x enabled, yzw sun direction
    float4 targetRect;           // x/y one destination texel, z/w destination size
    float4 skyViewParameters;    // x enables the 3D azimuth sky-view LUT
};

[[vk::binding(0, 4)]] RWTexture2D<float4> destinationImage : register(u0);

float3 srgbToLinear(float3 value) {
    return float3(value.x <= 0.04045 ? value.x / 12.92 : pow((value.x + 0.055) / 1.055, 2.4),
                  value.y <= 0.04045 ? value.y / 12.92 : pow((value.y + 0.055) / 1.055, 2.4),
                  value.z <= 0.04045 ? value.z / 12.92 : pow((value.z + 0.055) / 1.055, 2.4));
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const uint2 targetSize = uint2(targetRect.z + 0.5, targetRect.w + 0.5);
    if (pixel.x >= targetSize.x || pixel.y >= targetSize.y) {
        return;
    }
    const float2 uv0 = float2((pixel.x + 0.5) * targetRect.x, 1.0 - (pixel.y + 0.5) * targetRect.y);
    // The fullscreen vertex writes canonical clip space (+y up) without a backend rewrite, so the
    // attribute uv counts up from the bottom on a y-down backend. `skyParameters.y` is the y-up
    // flag: flipping into a top-left uv there keeps the view ray pointing up - without it the
    // Vulkan sky samples the cube's lower hemisphere and comes out black.
    const float2 uv = skyParameters.y > 0.5 ? uv0 : float2(uv0.x, 1.0 - uv0.y);
    const float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    // The engine uses a zero-to-one depth range: near plane is clip z = 0, far plane z = 1.
    // `inverseViewProjection` is the canonical (un-mirrored) view-projection: the ray is built from
    // a top-left uv in canonical clip space, so a backend-mirrored matrix flips the sky on Vulkan.
    const float4 nearPoint = mul(inverseViewProjection, float4(ndc, 0.0, 1.0));
    const float4 farPoint = mul(inverseViewProjection, float4(ndc, 1.0, 1.0));
    const float3 direction = normalize(farPoint.xyz / farPoint.w - nearPoint.xyz / nearPoint.w);
    float3 colour = srgbToLinear(skyTexture.Sample(skySampler, direction).rgb) * skyParameters.x;
    if (atmosphereParameters.x > 0.5) {
        const float viewZenith = acos(clamp(direction.y, -1.0, 1.0)) / 3.141592653589793;
        const float sunZenith = acos(clamp(atmosphereParameters.z, -1.0, 1.0)) / 3.141592653589793;
        float3 atmosphere;
        if (skyViewParameters.x > 0.5) {
            const float azimuth = atan2(direction.z, direction.x)
                / 6.283185307179586 + 0.5;
            atmosphere = skyViewLut.SampleLevel(skyViewSampler,
                float3(viewZenith, sunZenith, saturate(azimuth)), 0).rgb;
        } else {
            atmosphere = atmosphereLut.SampleLevel(atmosphereSampler,
                float2(viewZenith, sunZenith), 0).rgb;
        }
        colour += atmosphere;
    }
    destinationImage[pixel] = float4(colour, 1.0);
}
