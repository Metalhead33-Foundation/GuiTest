// Image-space lens flare: the ghost/halo/streak look layer of `Gfx::lensFlareLayer`
// (`GFX/LteLensFlare.hpp`), added to the scene colour it reads.
#include "procedural_noise.hlsl"
[[vk::binding(0, 0)]] Texture2D<float4> sceneColour : register(t0);
[[vk::binding(0, 1)]] SamplerState flareSampler : register(s0);

// One visible screen flare, as `LensFlarePass::setFlares` packs it: xy NDC position (canonical,
// y up), z size in pixels; then rgb colour already premultiplied by the visibility.
struct FlareRecord {
    float4 positionSize;
    float4 colourVisibility;
};
[[vk::binding(0, 3)]] StructuredBuffer<FlareRecord> flares : register(t0);

[[vk::binding(0, 2)]] cbuffer LensFlareConstants : register(b0) {
    float4 layer;     // x intensity, y ghostCount, z ghostSpacing, w ghostSizeScale
    float4 ring;      // x haloRadius, y haloThickness, z haloWeight, w flareCount
    float4 ray;       // x streakLength, y streakWidth, z streakWeight, w reserved
    float4 texelSize; // x/y one texel, z aspect (width/height), w flipV
    float4 noise;     // x streak noise frequency, y strength, z ghost CA, w seed (24-bit float)
};

[[vk::binding(0, 4)]] RWTexture2D<float4> destinationImage : register(u0);

// Matches `Gfx::flareWindow`: a cubic plateau window of half-width @p radius around @p centre.
float flareWindow(float x, float centre, float radius) {
    if (radius <= 1e-6) {
        return 0.0;
    }
    const float d = min(abs(x - centre) / radius, 1.0);
    return 1.0 - d * d * (3.0 - 2.0 * d);
}

// Angular noise mask on the streak, mirroring `Gfx::flareStreakNoise`.
float flareStreakNoise(float2 offset) {
    const float strength = saturate(noise.y);
    if (strength <= 0.0) {
        return 1.0;
    }
    const float angle = atan2(offset.y, offset.x) / 6.28318530718;
    const float radial = length(offset);
    const float frequency = max(noise.x, 0.0);
    const float value = procLatticeGradient2D(angle * frequency, radial * frequency,
        uint(noise.w + 0.5));
    const float mask = 0.35 + 0.65 * value;
    return lerp(1.0, mask, strength);
}

// The flare layer at @p uv (NDC-up: y up, (0, 0) bottom-left), in height units around the centre.
float3 flareLayer(float2 uv) {
    const float aspect = texelSize.z;
    const float2 p = (uv - 0.5) * float2(aspect, 1.0);
    const int count = int(ring.w + 0.5);
    const int ghosts = clamp(int(layer.y + 0.5), 0, 8);
    float3 sum = float3(0.0, 0.0, 0.0);
    for (int f = 0; f < count; ++f) {
        const FlareRecord record = flares[f];
        const float2 lightUv = record.positionSize.xy * 0.5 + 0.5;
        const float2 lightPoint = (lightUv - 0.5) * float2(aspect, 1.0);
        const float3 colour = record.colourVisibility.rgb;
        const float radius = 0.5 * record.positionSize.z * texelSize.y;
        // Ghosts: mirrored copies along the light-to-centre axis, each a soft disc that grows
        // and fades with its index; per-channel center scaling gives chromatic aberration.
        const float aberration = clamp(noise.z, 0.0, 0.5);
        for (int g = 0; g < ghosts; ++g) {
            const float t = float(g + 1) * layer.z;
            const float2 ghost = lightPoint * (1.0 - t);
            const float ghostRadius = radius * layer.w * (1.0 + 0.35 * float(g));
            if (aberration > 0.0) {
                const float red = flareWindow(length(p - ghost * (1.0 - aberration)),
                    0.0, ghostRadius);
                const float green = flareWindow(length(p - ghost), 0.0, ghostRadius);
                const float blue = flareWindow(length(p - ghost * (1.0 + aberration)),
                    0.0, ghostRadius);
                sum += colour * float3(red, green, blue) / float(g + 1);
            } else {
                sum += colour * (flareWindow(length(p - ghost), 0.0, ghostRadius)
                    / float(g + 1));
            }
        }
        // Halo: a ring around the screen centre.
        sum += colour * (ring.z * flareWindow(length(p), ring.x, ring.y));
        // Streak: a horizontal anamorphic band through the light, broken by the angular mask.
        const float2 offset = p - lightPoint;
        sum += colour * (ray.z * flareWindow(offset.x, 0.0, ray.x)
            * flareWindow(offset.y, 0.0, ray.y) * flareStreakNoise(offset));
    }
    return sum * layer.x;
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const uint2 targetSize = uint2(round(1.0 / max(texelSize.xy, float2(1e-6, 1e-6))));
    if (pixel.x >= targetSize.x || pixel.y >= targetSize.y) {
        return;
    }
    const float2 sampleUv = float2((pixel.x + 0.5) * texelSize.x, (pixel.y + 0.5) * texelSize.y);
    // `texelSize.w` is the y-up flag (1 on OpenGL, 0 on Vulkan). The scene target is copied
    // pixel-for-pixel (`sampleUv`); `flareLayer` expects NDC-up (0, 0) = bottom-left.
    const float2 flareUv = texelSize.w > 0.5 ? sampleUv : float2(sampleUv.x, 1.0 - sampleUv.y);
    const float3 scene = sceneColour.SampleLevel(flareSampler, sampleUv, 0).rgb;
    destinationImage[pixel] = float4(scene + flareLayer(flareUv), 1.0);
}
