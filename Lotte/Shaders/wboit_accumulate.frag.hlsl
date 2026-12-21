// WBOIT emit, additive accumulation pass: writes `colour * coverage * weight` / `coverage *
// weight` into attachment 0, and `coverage * weight * distance` into attachment 1 (the weighted
// depth moment the layered resolve divides by `accumulation.a` for a layer's mean depth). Both
// attachments blend additively `(One, One)`, so the same pass fills the accumulation and the
// moment; `Material::accumulateLayeredWeightedBlended` is the CPU twin. The layer discard routes
// each fragment to the pass whose stochastic layer matches.
#include "wboit_common.hlsl"

struct WboitAccumulateOutput {
    float4 accumulation : SV_Target0;
    float4 depthMoment : SV_Target1;
};

WboitAccumulateOutput main(VsOutput input) {
    WboitAccumulateOutput output;
    const WboitFragment fragment = wboitShade(input);
    if (!(fragment.coverage > 0.0)) {
        discard;
    }
    // The alpha cut-out contract of `SurfaceConstants::passesAlphaTest` (flags.y, cutoff in w).
    if (surface.flags.y != 0 && fragment.coverage < surface.surfaceParameters.w) {
        discard;
    }
    if (!wboitAcceptsLayer(input.position.xy)) {
        discard;
    }
    const float distance = length(cameraPosition.xyz - input.worldPosition);
    const float weight = fragment.coverage * wboitWeight(distance);
    output.accumulation = float4(fragment.radiance * fragment.coverage * weight,
        fragment.coverage * weight);
    output.depthMoment = float4(fragment.coverage * weight * distance, 0.0, 0.0, 0.0);
    return output;
}
