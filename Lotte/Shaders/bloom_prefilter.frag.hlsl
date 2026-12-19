// The bloom chain's bright pass (`Lotte::Gfx::bloomPrefilter`).
//
// One fullscreen fragment per half-resolution target texel: read the linear HDR scene, keep what is
// above the threshold, and scale it by its contribution through the soft knee. Below the threshold
// the output is exactly zero - a bright pass that "almost" passes a midtone is a bloom that fogs the
// whole picture.
//
// The curve is the reference's, term for term (`Gfx::BloomPyramid`, `bloomPrefilter`), which
// `UnitTests '[bloom]'` pins on the CPU side; nothing here executes in the test suite.

[[vk::binding(0, 0)]] Texture2D<float4> sceneTexture : register(t0);
[[vk::binding(0, 1)]] SamplerState bloomSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer BloomConstants : register(b0) {
    float2 texelSize; // one texel of the level's source
    float threshold;
    float softKnee;
    float weight;     // the combine's weight, 0.5
    float physical; // 1 enables the luminance-normalised physical prefilter
    float pad1;
    float pad2; // 32 bytes, matching Gfx::BloomUniforms
};

struct VsOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 main(VsOutput input) : SV_Target {
    // The fullscreen triangle writes canonical (+y up) positions, so the attribute uv counts up
    // from the bottom on a y-down backend: every fullscreen pass samples with v flipped, which
    // is what keeps the picture upright on both APIs.
    const float2 uv = float2(input.uv.x, 1.0 - input.uv.y);
    const float3 colour = max(sceneTexture.SampleLevel(bloomSampler, uv, 0).rgb, 0.0);
    const float brightness = max(colour.r, max(colour.g, colour.b));
    if (brightness <= threshold) {
        return float4(0.0, 0.0, 0.0, 1.0);
    }
    float contribution = brightness - threshold;
    if (softKnee > 0.0) {
        float soft = brightness - threshold + softKnee;
        soft = clamp(soft, 0.0, 2.0 * softKnee);
        soft = soft * soft / (4.0 * softKnee + 1e-5);
        contribution = max(soft, contribution);
    }
    if (physical > 0.5) {
        const float luma = max(dot(colour, float3(0.2126, 0.7152, 0.0722)), 1e-4);
        return float4(colour * (contribution / brightness / sqrt(luma)), 1.0);
    }
    return float4(colour * (contribution / brightness), 1.0);
}
