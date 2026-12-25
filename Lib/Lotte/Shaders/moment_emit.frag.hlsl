// Moment-based OIT emit, first pass: the fragment's absorbance moments.
//
// One additive output: `(tau, tau z, tau z^2, tau z^3)` with `tau = -ln(1 - alpha)` and `z` the
// log-warped view depth in [-1, 1]. Summed over every transparent fragment in any order that is
// the absorbance measure's first four power moments - no ordering, no atomics, one pass for the
// whole stack. The CPU twin is `Material::accumulateMomentTransmittance`
// (`Lotte/Material/LteTransparency.hpp`); the shading is `wboit_common.hlsl`'s `wboitShade`, the
// same one-sun PBR fragment the weighted tier uses, and the weight range block carries the near
// and far planes the depth warp needs (`WboitPass::setWeightRange`).
#include "wboit_common.hlsl"

// `Material::momentDepth`: the logarithmic warp, near -> -1 and far -> +1.
float momentDepth(float viewDepth, float nearPlane, float farPlane) {
    const float near = max(nearPlane, 1e-4);
    const float far = max(farPlane, near * 1.0001);
    const float span = log(far / near);
    const float depth = clamp(viewDepth, near, far);
    const float t = span > 1e-6 ? log(depth / near) / span : 0.0;
    return 2.0 * t - 1.0;
}

float4 main(VsOutput input) : SV_Target {
    WboitFragment fragment;
    if (!wboitShade(input, fragment)) {
        discard;
    }
    // `Material::kMomentMaxCoverage`: the clamp that keeps `-ln(1 - alpha)` finite.
    const float coverage = min(fragment.coverage, 0.999);
    const float absorbance = coverage > 0.0 ? -log(1.0 - coverage) : 0.0;
    const float depth = momentDepth(wboitViewDepth(input.worldPosition), wboitWeightRange.x,
        wboitWeightRange.y);
    const float squared = depth * depth;
    return float4(absorbance, absorbance * depth, absorbance * squared, absorbance * squared * depth);
}
