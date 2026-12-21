// WBOIT emit, additive accumulation pass: writes `colour * coverage * weight` in rgb and
// `coverage * weight` in alpha, blended with `(One, One)` into the `RGBA16F` accumulation target.
// The twin of `Material::accumulateWeightedBlended`; the resolve (`wboit_resolve.comp.hlsl`)
// divides rgb by alpha and composites over the opaque scene.
#include "wboit_common.hlsl"

float4 main(VsOutput input) : SV_Target {
    const WboitFragment fragment = wboitShade(input);
    if (!(fragment.coverage > 0.0)) {
        discard;
    }
    // The alpha cut-out contract of `SurfaceConstants::passesAlphaTest` (flags.y, cutoff in w).
    if (surface.flags.y != 0 && fragment.coverage < surface.surfaceParameters.w) {
        discard;
    }
    const float distance = length(cameraPosition.xyz - input.worldPosition);
    const float weight = fragment.coverage * wboitWeight(distance);
    return float4(fragment.radiance * fragment.coverage * weight, fragment.coverage * weight);
}
