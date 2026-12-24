// WBOIT emit, multiplicative revealage pass: writes coverage as the source colour, blended with
// `(Zero, OneMinusSrcAlpha)` so `dst *= (1 - coverage)` into the `RGBA16F` revealage target.
// The twin of `WeightedBlendedBuffer::revealage` in `Material::accumulateWeightedBlended`.
#include "wboit_common.hlsl"

float4 main(VsOutput input) : SV_Target {
    const WboitFragment fragment = wboitShade(input);
    if (!(fragment.coverage > 0.0)) {
        discard;
    }
    if (surface.flags.y != 0 && fragment.coverage < surface.surfaceParameters.w) {
        discard;
    }
    if (!wboitAcceptsLayer(input.position.xy)) {
        discard;
    }
    return float4(fragment.coverage, fragment.coverage, fragment.coverage, fragment.coverage);
}
