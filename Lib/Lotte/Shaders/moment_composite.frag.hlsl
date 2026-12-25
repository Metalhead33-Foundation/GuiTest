// Moment-based OIT composite, second pass: the fragment's colour weighted by the transmittance
// reconstructed from the moments the first pass accumulated.
//
// One additive output, `(colour * alpha * T_before, alpha * T_before)`: the premultiplied colour
// and the weight the accumulation target sums (the resolve renormalises by the weight sum).
// `T_before` is the transmittance *in front* of the fragment, `exp(-F(z))` from the moments via
// the two-atom moment match, divided by the fragment's own `(1 - alpha)` so no depth comparison
// is needed. The CPU twin is `Material::momentFragmentContribution`.
#include "wboit_common.hlsl"

[[vk::binding(2, 0)]] Texture2D<float4> momentTexture : register(t2);

// `Material::momentDepth`: the logarithmic warp, near -> -1 and far -> +1.
float momentDepth(float viewDepth, float nearPlane, float farPlane) {
    const float near = max(nearPlane, 1e-4);
    const float far = max(farPlane, near * 1.0001);
    const float span = log(far / near);
    const float depth = clamp(viewDepth, near, far);
    const float t = span > 1e-6 ? log(depth / near) / span : 0.0;
    return 2.0 * t - 1.0;
}

// `Material::reconstructMomentTransmittance`: the two-atom solve for four power moments (the
// roots of the monic orthogonal polynomial of the sequence and the weights that reproduce b0 and
// b1), evaluated as the transmittance in front of `depth`.
float momentReconstructTransmittance(float4 moments, float depth) {
    const float b0 = moments.x;
    if (!(b0 > 1e-8)) {
        return 1.0;
    }
    const float b1 = moments.y;
    const float b2 = moments.z;
    const float b3 = moments.w;
    const float determinant = b0 * b2 - b1 * b1;
    float c0 = 0.0;
    float c1 = 0.0;
    if (abs(determinant) > 1e-5 * max(b0 * b2, 1e-12)) {
        c0 = (b1 * b3 - b2 * b2) / determinant;
        c1 = (b1 * b2 - b0 * b3) / determinant;
    } else {
        // A rank-one moment sequence is a single fragment: a double root at its depth.
        const float mean = b1 / b0;
        c0 = mean * mean;
        c1 = -2.0 * mean;
    }
    const float discriminant = c1 * c1 - 4.0 * c0;
    float z1 = -0.5 * c1;
    float z2 = z1;
    if (discriminant > 0.0) {
        const float root = sqrt(discriminant);
        z1 = 0.5 * (-c1 - root);
        z2 = 0.5 * (-c1 + root);
    }
    float w1 = 0.5 * b0;
    float w2 = 0.5 * b0;
    if (z2 - z1 > 1e-6) {
        w1 = (b1 - b0 * z2) / (z1 - z2);
        w2 = b0 - w1;
    }
    w1 = max(w1, 0.0);
    w2 = max(w2, 0.0);
    float absorbance = 0.0;
    // `Material::kMomentDepthEpsilon`: the atom of the fragment being shaded sits at its own
    // depth up to rounding, so the query counts it - the self-exclusion divides it out again.
    if (z1 <= depth + 1e-4) {
        absorbance += w1;
    }
    if (z2 <= depth + 1e-4) {
        absorbance += w2;
    }
    return exp(-absorbance);
}

float4 main(VsOutput input) : SV_Target {
    WboitFragment fragment;
    if (!wboitShade(input, fragment)) {
        discard;
    }
    const float coverage = min(fragment.coverage, 0.999);
    const float depth = momentDepth(wboitViewDepth(input.worldPosition), wboitWeightRange.x,
        wboitWeightRange.y);
    const float4 moments = momentTexture.Load(int3(int2(input.position.xy), 0));
    const float behind = momentReconstructTransmittance(moments, depth);
    const float transmittance = behind / max(1.0 - coverage, 0.001);
    const float weight = coverage * transmittance;
    return float4(fragment.radiance * weight, weight);
}
