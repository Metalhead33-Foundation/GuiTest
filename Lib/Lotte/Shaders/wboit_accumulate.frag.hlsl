// WBOIT emit, one pass per layer, single-layer variant: attachment 0 (`RGBA16F`) carries the
// premultiplied weighted colour in `rgb` and the fragment's coverage in `a` - the blend state's
// alpha factors turn that coverage into the revealage product - and attachment 1 (`R16F`)
// accumulates the weight sum the resolve divides by. One blend state covers both attachments
// (`(One, One)` on the colour channels, `(Zero, OneMinusSrcAlpha)` on the alpha channel, see
// `WboitPass::recordEmitPass`), which is why the two halves of WBOIT no longer need a pass each
// and why the single-layer target has no depth-moment attachment at all.
// `Material::accumulateWeightedBlended` is the CPU twin.
#include "wboit_common.hlsl"

struct WboitAccumulateOutput {
    float4 accumulation : SV_Target0;
    float4 weightSum : SV_Target1;
};

WboitAccumulateOutput main(VsOutput input) {
    WboitFragment fragment;
    if (!wboitShade(input, fragment)) {
        discard;
    }
    WboitAccumulateOutput output;
    output.accumulation = float4(fragment.radiance * fragment.weightSum, fragment.coverage);
    output.weightSum = float4(fragment.weightSum, 0.0, 0.0, 0.0);
    return output;
}
