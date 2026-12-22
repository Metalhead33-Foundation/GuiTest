// Shared water surface stage code: the WaterConstants block and the HLSL twins of
// `Lotte/Material/LteWater.hpp` (`waterDepthWeight`, `waterDisplacementFade`,
// `waterNormalFromSlopes`, `waterFresnel`, `waterFoam`, `waterSubsurface`, `waterRadiance`).
//
// The model follows Acerola's `FFTWater.shader` (MIT, https://github.com/GarrettGunnell/Water),
// reduced to the bounded slice: depth-blended meso normal, Schlick Fresnel at water's F0 = 0.02,
// the subsurface scatter sum, the cubemap reflection and the foam mix.
#ifndef LOTTE_WATER_COMMON_HLSL
#define LOTTE_WATER_COMMON_HLSL

#include "frame_constants.hlsl"

// `Gfx::WaterConstants`, member for member (160 bytes).
struct WaterBlock {
    float4 cascadeTiles;  // 1 / patch_c per cascade: uv = worldXZ * tile
    float4 displacement;  // x scale, y fade distance, z fade attenuation, w vertex LOD bias
    float4 normal;        // x strength, y depth attenuation, z foam depth attenuation, w foam strength
    float4 scatter;       // x strength, y wave-peak, z shadow, w bubble density
    float4 surface;       // x environment strength, y roughness, z foam roughness, w reflection strength
    float4 scatterColour; // rgb scatter colour, a reserved
    float4 bubbleColour;  // rgb bubble colour, a reserved
    float4 foamColour;    // rgb foam colour, a reserved
    uint4 counts;         // x cascades, y foam texture bound, z/w reserved
    float4 texelSize;     // x/y inverse target extents (screen-space reflection uv), z/w reserved
};
[[vk::binding(1, 2)]] cbuffer WaterBlockConstants : register(b1) { WaterBlock water; };

float waterDepthWeight(float depth, float attenuation) {
    return pow(saturate(depth), max(attenuation, 0.0));
}

float waterDisplacementFade(float distance) {
    const float fadeDistance = max(water.displacement.y, 1e-3);
    return waterDepthWeight(1.0 - distance / fadeDistance, water.displacement.z);
}

float3 waterNormalFromSlopes(float2 slopes, float depthWeight) {
    const float3 meso = normalize(float3(-slopes.x, 1.0, -slopes.y));
    return normalize(lerp(float3(0.0, 1.0, 0.0), meso, saturate(depthWeight)));
}

float waterFresnel(float nDotV) {
    const float base = 1.0 - saturate(nDotV);
    const float fifth = base * base * base * base * base;
    return 0.02 + 0.98 * fifth;
}

float waterFoam(float foamField, float depth) {
    return saturate(foamField * water.normal.w) * waterDepthWeight(depth, water.normal.z);
}

// Combines two cascades' foam coverage into one field (`1 - (1 - a)(1 - b)`): the coverage union,
// not the sum. Summing four saturating fields exceeded 1 almost everywhere (the reference sums,
// but its gentler sea rarely saturates a layer), so the surface turned solid foam colour.
float waterFoamCombine(float accumulated, float sample) {
    return saturate(accumulated + sample * (1.0 - accumulated));
}

float3 waterSubsurface(float3 normal, float3 lightDir, float3 viewDir, float height,
                       float3 sunIrradiance) {
    const float nDotL = max(dot(normal, lightDir), 0.0);
    const float vDotN = max(dot(normal, viewDir), 0.0);
    const float facing = max(dot(lightDir, -viewDir), 0.0);
    const float facing4 = facing * facing * facing * facing;
    const float back = saturate(0.5 - 0.5 * dot(lightDir, normal));
    const float k1 = water.scatter.y * max(height, 0.0) * facing4 * back * back * back;
    const float k2 = water.scatter.x * vDotN * vDotN;
    const float k3 = water.scatter.z * nDotL;
    return sunIrradiance * (water.scatterColour.rgb * (k1 + k2 + k3)
        + water.bubbleColour.rgb * water.scatter.w);
}

float3 waterRadiance(float fresnel, float3 environment, float3 subsurface, float3 specular,
                     float foam) {
    const float3 radiance = (1.0 - fresnel) * subsurface + specular + fresnel * environment;
    return lerp(max(radiance, float3(0.0, 0.0, 0.0)), water.foamColour.rgb, saturate(foam));
}

// The screen-space reflection variant: `reflection` is added to the environment before the weight.
float3 waterRadiance(float fresnel, float3 environment, float3 reflection, float3 subsurface,
                     float3 specular, float foam) {
    return waterRadiance(fresnel, environment + reflection, subsurface, specular, foam);
}

#endif // LOTTE_WATER_COMMON_HLSL
