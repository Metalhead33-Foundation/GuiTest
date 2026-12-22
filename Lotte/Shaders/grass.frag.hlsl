// Grass blade fragment stage: the material's base-colour map, per-instance and tip colour variation,
// the alpha test (`alphaTestParameters.x` -> hashed alpha via `procInterleavedGradientNoise`) and
// the one-sun PBR core (`shadeDirectionalPbr`, the same `Material::shadePbr` subset the shell pass
// uses). Linear radiance out: gamma and tonemapping stay in the composite pass.
//
// The material path follows the card's "`alphaMode` path": a texture cutout discards below half
// coverage, or stochastically when the frame block turns hashed alpha on, exactly like the forward
// shader's `lambert.frag`.
#include "procedural_noise.hlsl"
#include "pbr_shading.hlsl"
#include "grass_common.hlsl"

// `Material::SurfaceConstants`, member for member (64 bytes).
struct SurfaceConstants {
    float4 baseColour;
    uint4 flags;
    float4 surfaceParameters;
    float4 emissive;
};
[[vk::binding(2, 2)]] cbuffer Surface : register(b2) { SurfaceConstants surface; };

[[vk::binding(0, 0)]] Texture2D<float4> baseColourTexture : register(t0);
[[vk::binding(0, 1)]] SamplerState grassSampler : register(s0);

struct VsOutput {
    float4 position : SV_Position;
    [[vk::location(0)]] float3 normal : NORMAL;
    [[vk::location(1)]] float3 worldPosition : TEXCOORD0;
    [[vk::location(2)]] float2 uv : TEXCOORD1;
    [[vk::location(3)]] nointerpolation float instanceHash : TEXCOORD2;
};

float4 main(VsOutput input) : SV_Target {
    const float4 baseSample = baseColourTexture.Sample(grassSampler, input.uv);
    const float mask = saturate(grass.colour.a);
    const float opacity = saturate(baseSample.a * surface.baseColour.a
        * lerp(1.0, grassStrandCoverage(input.uv), mask));
    if (alphaTestParameters.x > 0.5) {
        if (opacity < 0.999
            && procInterleavedGradientNoise(input.position.xy, uint(alphaTestParameters.y + 0.5))
                   >= opacity) {
            discard;
        }
    } else if (opacity < 0.5) {
        discard;
    }

    // Per-instance tint from the hash (blade-to-blade variation) and a tip brightening so the
    // silhouette reads against the ground; both multiply the material's linear albedo.
    const float hash = saturate(input.instanceHash);
    const float3 bladeTint = lerp(float3(0.55, 0.55, 0.55), float3(1.0, 1.0, 1.0), hash);
    const float tip = lerp(0.75, 1.15, saturate(input.uv.y));
    const float3 albedo = saturate(srgbToLinear(baseSample.rgb) * surface.baseColour.rgb
        * grass.colour.rgb * bladeTint * tip);
    const float metallic = saturate(surface.surfaceParameters.x);
    const float roughness = saturate(surface.surfaceParameters.y);
    const float3 radiance = shadeDirectionalPbr(albedo, metallic, roughness, input.normal,
        cameraPosition.xyz - input.worldPosition, lightDirection.xyz, lightColour.rgb, ambient.rgb,
        1.0);
    return float4(radiance, 1.0);
}
