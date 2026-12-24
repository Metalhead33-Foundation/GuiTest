// Water surface fragment stage: the summed slope tiles become the meso normal (depth blended), then
// Schlick Fresnel, GGX sun specular, the environment reflection, subsurface scatter and foam -
// transcribing `Material/LteWater.hpp`. Direct light uses the shared `shadowVisibility`
// (`shadow_visibility.hlsl`), so the water reads the same cascades as the forward pass.
//
// Foam comes from `OceanFftPass::foamTexture()` (`ocean_foam.comp`'s diffused `R32F` array, slot 16)
// when `counts.y` says one is bound, else from the displacement array's alpha. A screen-space
// reflection target (slot 17, `ScreenSpaceReflectionPass`) is sampled at the pixel's screen UV:
// alpha 1 is a traced hit and replaces the environment reflection scaled by `surface.w`, alpha 0
// is a miss and keeps the sky cube; when none is bound the slot holds a 1x1 black texel and the
// strength is zero. Every cascade array is read through `Sample`, so the mip chain `OceanFftPass`
// generates filters the slopes and the foam that a single level would alias at grazing angles.
#include "pbr_shading.hlsl"
#include "shadow_visibility.hlsl"
#include "water_common.hlsl"

[[vk::binding(14, 0)]] Texture2DArray<float4> displacementTextures : register(t14);
[[vk::binding(15, 0)]] Texture2DArray<float2> slopeTextures : register(t15);
[[vk::binding(16, 0)]] Texture2DArray<float> foamTextures : register(t16);
[[vk::binding(17, 0)]] Texture2D<float4> reflectionTexture : register(t17);
[[vk::binding(10, 0)]] TextureCube<float4> environmentCube : register(t12);
[[vk::binding(1, 1)]] SamplerState waterSampler : register(s1);
[[vk::binding(6, 1)]] SamplerState environmentSampler : register(s3);

struct VsOutput {
    float4 position : SV_Position;
    [[vk::location(0)]] float3 worldPosition : TEXCOORD0;
    [[vk::location(1)]] float fade : TEXCOORD1;
    [[vk::location(2)]] float2 surfaceXZ : TEXCOORD2;
};

float4 main(VsOutput input) : SV_Target {
    const uint cascades = min(water.counts.x, 4u);
    float2 slopes = float2(0.0, 0.0);
    float foamField = 0.0;
    float height = 0.0;
    for (uint cascade = 0u; cascade < cascades; ++cascade) {
        // The cascade fields live on the undisplaced lattice (`surfaceXZ`); sampling them at the
        // displaced position feeds the choppy horizontal displacement back into the lookup and
        // warps the slopes and foam into rings wherever the displacement map pinches.
        const float2 uv = input.surfaceXZ * water.cascadeTiles[cascade];
        const float4 displacementFoam =
            displacementTextures.Sample(waterSampler, float3(uv, cascade));
        slopes += slopeTextures.Sample(waterSampler, float3(uv, cascade)).xy;
        // Foam is a coverage per cascade: combine it as a union (`waterFoamCombine`), not a sum.
        if (water.counts.y > 0u) {
            foamField = waterFoamCombine(foamField,
                foamTextures.Sample(waterSampler, float3(uv, cascade)).x);
        } else {
            foamField = waterFoamCombine(foamField, displacementFoam.a);
        }
        height += displacementFoam.y;
    }
    const float depthWeight = waterDepthWeight(input.fade, water.normal.y);
    const float3 normal = waterNormalFromSlopes(slopes * water.normal.x, depthWeight);
    const float3 viewDir = normalize(cameraPosition.xyz - input.worldPosition);
    const float3 lightDir = normalize(lightDirection.xyz);
    const float3 halfDir = normalize(viewDir + lightDir);
    const float nDotV = saturate(dot(normal, viewDir));
    const float nDotL = saturate(dot(normal, lightDir));
    const float nDotH = saturate(dot(normal, halfDir));
    const float vDotH = saturate(dot(viewDir, halfDir));
    const float visibility = shadowVisibility(input.worldPosition, nDotL, input.position.xy);
    const float3 sunIrradiance = lightColour.rgb * visibility;
    const float fresnel = waterFresnel(nDotV);
    const float foam = waterFoam(foamField, input.fade);
    const float roughness = saturate(water.surface.y + foam * water.surface.z);
    const float alpha = ggxAlpha(roughness);
    const float3 fresnelVector = fresnelSchlick(vDotH, float3(0.02, 0.02, 0.02));
    float3 specular = float3(0.0, 0.0, 0.0);
    if (nDotL > 0.0 && nDotV > 0.0) {
        specular = fresnelVector * (distributionGgx(nDotH, alpha)
            * visibilitySmithGgx(max(nDotV, 1e-3), max(nDotL, 1e-3), alpha))
            * (nDotL * sunIrradiance);
    }
    const float3 subsurface = waterSubsurface(normal, lightDir, viewDir, height, sunIrradiance);
    float3 environment = ambient.rgb;
    if (environmentParameters.x > 0.5) {
        const float3 reflectionDirection = reflect(-viewDir, normal);
        // Two mip selectors, whichever blurs more: the surface roughness, and the angle the
        // reflection vector sweeps across one pixel (the rippled normal makes a compact bright
        // spot of the sky alias into speckle when sampled at a fixed level - the reference's
        // `texCUBE` picks its level from the same screen-space derivatives). `faceWidth` is the
        // cube face size: a full mip chain has `w + 1` levels, so `2^w` texels across 90 degrees
        // and a level `k` texel subtends `(pi / 2) * 2^(k - w)` radians.
        const float faceWidth = exp2(max(environmentParameters.w, 0.0));
        const float cone = max(length(ddx(reflectionDirection)), length(ddy(reflectionDirection)));
        const float derivativeLod = log2(max(cone, 1e-6) * faceWidth / 1.5708);
        const float roughnessLod = water.surface.y * max(environmentParameters.w, 0.0);
        const float mip = clamp(max(derivativeLod, roughnessLod), 0.0,
            max(environmentParameters.w, 0.0));
        // The sky cube holds sRGB-encoded texels (`skybox.comp.hlsl` linearizes its own sample the
        // same way); sampling it raw turned the orange halo around the sun into a washed-out
        // white patch on the water.
        environment = srgbToLinear(
            environmentCube.SampleLevel(environmentSampler, reflectionDirection, mip).rgb)
            * environmentParameters.y;
    }
    environment *= water.surface.x;
    if (water.surface.w > 0.0) {
        const float2 screenUv = input.position.xy * water.texelSize.xy;
        const float4 traced = reflectionTexture.Sample(waterSampler, screenUv);
        // A traced hit replaces the sky reflection; a miss falls back to the cube sampled above.
        environment = lerp(environment, traced.rgb * water.surface.w, saturate(traced.a));
    }
    return float4(waterRadiance(fresnel, environment, subsurface, specular, foam), 1.0);
}
