// Shared metatile-roughness PBR building blocks: the HLSL twins of `Material::ggxAlpha`,
// `distributionGgx`, `visibilitySmithGgx`, `fresnelSchlick` and `srgbToLinear`
// (`Lotte/Material/LteShading.hpp`).
//
// Included by `lambert.frag.hlsl` (the forward surface function) and `shell.frag.hlsl` (the shell
// layers), so the GGX math and its four constants exist once. `lumina(1)/pi`, `kDielectricF0` and
// `kMinRoughness` are parsed out of `lambert.frag`'s cross-compiled GLSL by `UnitTests
// '[shading][shader]'`, which is why they stay plain constants here.
#ifndef LOTTE_PBR_SHADING_HLSL
#define LOTTE_PBR_SHADING_HLSL

// 1/pi: a Lambertian BRDF is albedo/pi, which is what makes a white surface under a uniform white
// environment return the environment's radiance instead of pi times it.
static const float kPiInverse = 0.3183098861837907;
// The exponent on the clamped cosine of the diffuse term. 1 is Lambert; GGX does not raise it, and
// keeping the constant keeps the `[shading]` comparison honest.
static const float kLambertExponent = 1.0;
// glTF's 4% reflectance for a dielectric: F0's value when metallic is 0.
static const float kDielectricF0 = 0.04;
// The roughness floor: alpha = roughness * roughness, and a zero alpha is an infinite mirror peak.
static const float kMinRoughness = 0.045;

// GGX's alpha from perceptual roughness, squared and clamped (`Material::ggxAlpha`).
float ggxAlpha(float roughness) {
    const float clamped = clamp(roughness, kMinRoughness, 1.0);
    return clamped * clamped;
}

// The GGX normal distribution (`Material::distributionGgx`).
float distributionGgx(float nDotH, float alpha) {
    const float a2 = alpha * alpha;
    const float d = nDotH * nDotH * (a2 - 1.0) + 1.0;
    return a2 / (3.141592653589793 * d * d);
}

// The height-correlated Smith visibility, already divided by 4 N.L N.V
// (`Material::visibilitySmithGgx`).
float visibilitySmithGgx(float nDotV, float nDotL, float alpha) {
    const float oneMinusA2 = 1.0 - alpha * alpha;
    const float vSquare = nDotV * nDotV * oneMinusA2 + alpha * alpha;
    const float lSquare = nDotL * nDotL * oneMinusA2 + alpha * alpha;
    return 0.5 / (nDotL * sqrt(vSquare) + nDotV * sqrt(lSquare));
}

// Schlick's Fresnel (`Material::fresnelSchlick`). The fifth power is written as five multiplies so
// the module's only `pow` is the diffuse cosine's: `[shading]` reads that exponent and checks it
// against `kLambertExponent`, and a second `pow` would make the check read the wrong one.
float3 fresnelSchlick(float vDotH, float3 f0) {
    const float oneMinus = 1.0 - vDotH;
    const float f = oneMinus * oneMinus * oneMinus * oneMinus * oneMinus;
    return f0 + (1.0 - f0) * f;
}

// Base colour and emission are authored in sRGB; the lighting math is linear.
float3 srgbToLinear(float3 value) {
    return pow(saturate(value), 2.2);
}

// Split-sum BRDF integration fit, matching `Material::integrateBrdf` (Karis/UE4 §4). Shared by the
// forward shader's IBL block and the directional helper below; its two channels are the split-sum
// pair, and their sum is the `F0 = 1` directional albedo the compensation below divides by.
float2 integrateBrdf(float nDotV, float roughness) {
    const float clampedV = clamp(nDotV, 0.0, 1.0);
    const float clampedRoughness = clamp(roughness, 0.0, 1.0);
    const float4 c0 = float4(-1.0, -0.0275, -0.572, 0.022);
    const float4 c1 = float4(1.0, 0.0425, 1.04, -0.04);
    const float4 r = clampedRoughness * c0 + c1;
    const float a004 = min(r.x * r.x, exp2(-9.28 * clampedV)) * r.x + r.y;
    return float2(-1.04, 1.04) * a004 + float2(r.z, r.w);
}

// Multiple-scattering energy compensation, matching `Material::specularMultiscatterScale`: the
// single-scatter GGX lobe loses energy to multiple scattering, so it is scaled by
// `1 + f0 * (1/r - 1)`, where `r` is the lobe's directional albedo at this `N dot V` - the
// split-sum pair's sum, whether it came from the fit above or from the BRDF LUT texture.
float3 specularMultiscatterScale(float3 f0, float2 brdf) {
    const float energy = max(brdf.x + brdf.y, 0.05);
    return float3(1.0, 1.0, 1.0) + saturate(f0) * (1.0 / energy - 1.0);
}

// `Material::normalizeOr` (`Lotte/Material/LteShading.hpp`): a unit vector, or `fallback` when the
// input has no length. `normalize(0)`, `rsqrt(0)` and `0 / 0` yield a NaN, and `saturate(NaN)` is
// not a clamp: a target that lowers saturate to `min(max(x, 0), 1)` gives 0 or 1 depending on how
// its min/max handles NaN, and a driver's GLSL `clamp()` gives whatever it gives, while the CPU
// twin's `Elv::Util::clamp01` propagates the NaN. So the guard sits *before* the hazard, the same
// rule and the same `1e-20` threshold as the twin (`[shading][nan]`).
float3 normalizeOr(float3 direction, float3 fallback) {
    const float lengthSquared = dot(direction, direction);
    // NaN and infinite lengths both take the fallback: `!(x > guard)` is true for NaN, and
    // `inf * rsqrt(inf)` would be `inf * 0`.
    return (lengthSquared > 1e-20 && isfinite(lengthSquared))
        ? direction * rsqrt(lengthSquared) : fallback;
}

// One directional light plus the ambient term: the core of `Material::shadePbr` (`LteShading.hpp`),
// shared by `shell.frag` and `grass.frag` so the two passes that are not the full forward shader do
// not keep a second copy of the GGX evaluation.
//
// `(diffuse + specular) * (N.L * lightColour) + albedo * (1 - metallic) * ambient *
// ambientOcclusion`, with `n`, `v`, `l` normalized here (guarded: `normalizeOr`). The forward
// shader's `lambert.frag` adds the shadow visibility and the punctual/IBL stacks on top of the same
// building blocks; this helper is the bounded "one sun + ambient" subset the pass-level shaders use.
float3 shadeDirectionalPbr(float3 albedo, float metallic, float roughness, float3 n, float3 v,
                           float3 l, float3 lightColour, float3 ambient, float ambientOcclusion) {
    const float3 normal = normalizeOr(n, float3(0.0, 1.0, 0.0));
    const float3 view = normalizeOr(v, float3(0.0, 0.0, 1.0));
    const float3 light = normalizeOr(l, float3(0.0, 1.0, 0.0));
    // `v + l` vanishes when the light is exactly behind the eye: the half vector falls back to the
    // shading normal rather than `normalize(0)`'s NaN.
    const float3 halfVector = normalizeOr(view + light, normal);
    const float nDotL = saturate(dot(normal, light));
    const float nDotV = saturate(dot(normal, view));
    const float nDotH = saturate(dot(normal, halfVector));
    const float vDotH = saturate(dot(view, halfVector));
    const float alpha = ggxAlpha(roughness);
    const float3 f0 = lerp(float3(kDielectricF0, kDielectricF0, kDielectricF0), albedo, metallic);
    float3 direct = float3(0.0, 0.0, 0.0);
    if (nDotL > 0.0 && nDotV > 0.0) {
        const float3 f = fresnelSchlick(vDotH, f0);
        const float3 specular = f * (distributionGgx(nDotH, alpha)
            * visibilitySmithGgx(nDotV, nDotL, alpha))
            * specularMultiscatterScale(f0, integrateBrdf(nDotV, roughness));
        const float3 diffuse = (float3(1.0, 1.0, 1.0) - f) * (1.0 - metallic) * albedo * kPiInverse;
        direct = (diffuse + specular) * (nDotL * lightColour);
    }
    return direct + albedo * (1.0 - metallic) * ambient * ambientOcclusion;
}

// `Material::specularOcclusion` (`Lotte/Material/LteLighting.hpp`): Lagarde's specular occlusion
// factor from the diffuse AO, N.V and roughness ("Moving Frostbite to PBR" §5.6.2). `ao == 1`
// gives exactly 1, so a caller without AO keeps every earlier result.
float specularOcclusion(float nDotV, float ambientOcclusion, float roughness) {
    const float ao = saturate(ambientOcclusion);
    const float view = saturate(nDotV);
    const float exponent = exp2(-16.0 * saturate(roughness) - 1.0);
    return saturate(pow(view + ao, exponent) - 1.0 + ao);
}

// `Material::horizonFade`: Russell's one-term horizon fade for normal-mapped reflections,
// `saturate(1 + dot(reflection, geometricNormal))^2` ("Horizon Occlusion for Normal Mapped
// Reflections", 2015). 1 for an unbent normal, falling to 0 as the reflection dips below the
// geometric horizon.
float horizonFade(float3 reflection, float3 geometricNormal) {
    const float horizon = saturate(1.0 + dot(reflection, geometricNormal));
    return horizon * horizon;
}

// `Material::refractionDirection` (`Lotte/Material/LteTransmission.hpp`): Snell's law, falling back
// to the mirror direction on total internal reflection (`glm::refract` returns zero there). The
// forward shader's cubemap refraction tier and the transmission pass's march share this one.
float3 refractionDirection(float3 incident, float3 outwardNormal, float ior) {
    const float3 refracted = refract(incident, outwardNormal, 1.0 / max(ior, 1.0));
    return dot(refracted, refracted) < 1e-8 ? reflect(incident, outwardNormal) : refracted;
}

// `Material::blendDetailNormal` (`Lotte/Material/LteShading.hpp`): a tiling detail normal blended
// into the base normal, both unit tangent-space samples with +z out. `reoriented` selects RNM
// (Barre-Brisebois & Hill, "Blending in Detail", 2012) over the cheap UDN blend; `strength`
// flattens the detail towards (0, 0, 1) first, so 0 returns `base`.
float3 blendDetailNormal(float3 base, float3 detail, bool reoriented, float strength) {
    const float3 b = dot(base, base) > 1e-12 ? normalize(base) : float3(0.0, 0.0, 1.0);
    const float amount = saturate(strength);
    if (!(amount > 0.0)) {
        return b;
    }
    const float3 d = dot(detail, detail) > 1e-12 ? normalize(detail) : float3(0.0, 0.0, 1.0);
    const float3 flatNormal = float3(0.0, 0.0, 1.0);
    const float3 mixed = lerp(flatNormal, d, amount);
    const float3 u = dot(mixed, mixed) > 1e-12 ? normalize(mixed) : flatNormal;
    if (!reoriented) {
        const float3 r = float3(b.x + u.x, b.y + u.y, b.z * u.z);
        return dot(r, r) > 1e-12 ? normalize(r) : b;
    }
    const float3 t = float3(b.x, b.y, b.z + 1.0);
    const float3 mirrored = float3(-u.x, -u.y, u.z);
    const float3 r = t * dot(t, mirrored) - mirrored * t.z;
    return dot(r, r) > 1e-12 ? normalize(r) : b;
}

// `Material::multiBounceAO` (`Lotte/Material/LteLighting.hpp`): Jimenez et al. 2016's coloured
// multi-bounce ambient-occlusion cubic, normalised so `occlusion == 1` returns exactly 1.
float3 multiBounceAO(float occlusion, float3 albedo) {
    const float ao = saturate(occlusion);
    const float3 reflectance = saturate(albedo);
    const float3 a = 2.0404 * reflectance - 0.3324;
    const float3 b = -4.7951 * reflectance + 0.6417;
    const float3 c = 2.7552 * reflectance + 0.6903;
    const float3 open = a + b + c;
    return saturate(((a * ao + b) * ao + c) * ao / open);
}

// `Material::ShIrradiance` (`Lotte/Material/LteSphericalHarmonics.hpp`): the L2 irradiance basis
// with the real-SH normalisation folded into the coefficients, so `coefficients[0]` is the mean
// irradiance and a direction multiplies the nine basis polynomials `shIrradianceBasis` returns.
// The `float4` slots per probe (`ShProbeFloat4s`): one per coefficient, `rgb` used.
static const uint kShProbeFloat4s = 9u;
static const float kShIrradianceProjection[9] = {
    0.25, 0.5, 0.5, 0.5, 0.9375, 0.9375, 0.078125, 0.9375, 0.234375
};

struct ShIrradianceBasis {
    float c0; float c1; float c2; float c3; float c4;
    float c5; float c6; float c7; float c8;
};

float shIrradianceBasisTerm(ShIrradianceBasis basis, uint index) {
    if (index == 0u) { return basis.c0; }
    if (index == 1u) { return basis.c1; }
    if (index == 2u) { return basis.c2; }
    if (index == 3u) { return basis.c3; }
    if (index == 4u) { return basis.c4; }
    if (index == 5u) { return basis.c5; }
    if (index == 6u) { return basis.c6; }
    if (index == 7u) { return basis.c7; }
    return basis.c8;
}

// `Material::shBasis`: `B_i(n)` for a unit @p n.
ShIrradianceBasis shIrradianceBasis(float3 n) {
    ShIrradianceBasis basis;
    basis.c0 = 1.0;
    basis.c1 = n.y;
    basis.c2 = n.z;
    basis.c3 = n.x;
    basis.c4 = n.x * n.y;
    basis.c5 = n.y * n.z;
    basis.c6 = 3.0 * n.z * n.z - 1.0;
    basis.c7 = n.x * n.z;
    basis.c8 = n.x * n.x - n.y * n.y;
    return basis;
}

#endif // LOTTE_PBR_SHADING_HLSL
