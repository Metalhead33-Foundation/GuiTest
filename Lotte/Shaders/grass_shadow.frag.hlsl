// Grass shadow fragment stage: the coverage cut of `grass.frag` (the base-colour alpha test, hashed
// when the frame block has hashed alpha on) and nothing else - the depth attachment is the output.
//
// The same texture, sampler, surface block and `alphaTestParameters` the visible blades use, so a
// blade's shadow has the same silhouette as the blade itself.
#include "procedural_noise.hlsl"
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
    [[vk::location(0)]] float2 uv : TEXCOORD0;
    [[vk::location(1)]] nointerpolation float instanceHash : TEXCOORD1;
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
    return float4(0.0, 0.0, 0.0, 1.0);
}
