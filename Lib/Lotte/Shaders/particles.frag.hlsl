// Soft-particle fragment stage: fade against the opaque scene depth.
[[vk::binding(0, 0)]] Texture2D<float> sceneDepthTexture : register(t0);
[[vk::binding(0, 1)]] SamplerState particleSampler : register(s0);
[[vk::binding(1, 2)]] cbuffer ParticleFade : register(b1) {
    float4 fadeParameters; // x fadeDistance
};

struct VsOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float4 colour : COLOR0;
    float2 screenUv : TEXCOORD1;
};

float4 main(VsOutput input) : SV_Target {
    const float sceneDepth = sceneDepthTexture.SampleLevel(particleSampler, input.screenUv, 0);
    const float fragmentDepth = input.position.z / max(abs(input.position.w), 1e-5);
    const float fadeDistance = max(fadeParameters.x, 0.0);
    float fade = 1.0;
    if (fadeDistance > 0.0) {
        fade = saturate((sceneDepth - fragmentDepth) / fadeDistance);
    }
    const float2 centred = input.uv * 2.0 - 1.0;
    const float shape = saturate(1.0 - dot(centred, centred));
    return float4(input.colour.rgb, input.colour.a * shape * fade);
}
