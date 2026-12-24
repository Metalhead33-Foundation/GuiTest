// Shell shadow fragment stage: the strand coverage cut of `shell.frag` (`shellStrandCoverage` and,
// when the frame block has hashed alpha on, `procInterleavedGradientNoise`) and nothing else - the
// depth attachment is the output.
#include "shell_common.hlsl"

struct VsOutput {
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
    [[vk::location(1)]] nointerpolation float shellLayer : TEXCOORD1;
};

float4 main(VsOutput input) : SV_Target {
    const float layerCount = shell.shellAo.z;
    const float coverage = shellStrandCoverage(input.uv, input.shellLayer, layerCount);
    if (!(coverage > 0.0)) {
        discard;
    }
    if (alphaTestParameters.x > 0.5
        && procInterleavedGradientNoise(input.position.xy, uint(alphaTestParameters.y + 0.5))
               >= coverage) {
        discard;
    }
    return float4(0.0, 0.0, 0.0, 1.0);
}
