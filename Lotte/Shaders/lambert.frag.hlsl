// Cook-Torrance GGX, the shipping rung of the BRDF ladder (`docs/graphics/RENDERING_ROADMAP.md`
// §5.2). The module keeps the `lambert.*` name it shipped under, because the pass that binds it and
// the tests that name it are named after the pass, not the BRDF; this header states that rather
// than letting the name lie silently.
//
// This is the transcription of `Lotte::Material::shadePbr` (`Lotte/Material/LteShading.hpp`), and
// the two are compared by `UnitTests '[shading]'`: the reference's frozen rows pin the arithmetic,
// and the test parses this module's cross-compiled GLSL for the constants it exposes
// (`kPiInverse`, `kLambertExponent`, `kDielectricF0`, `kMinRoughness`), so editing one side without
// the other fails.
//
// Linearity: the inputs are linear radiance, the output is linear radiance. Gamma, tonemap and
// dithering happen once, in the composite pass (`Gfx::ColorGradingPass`), never here.

[[vk::binding(0, 0)]] cbuffer FrameConstants : register(b0) {
    column_major float4x4 viewProjection;
    float4 lightDirection; // xyz: direction towards the light, world space
    float4 lightColour;    // rgb: radiance along lightDirection
    float4 ambient;        // rgb: radiance added regardless of orientation
    float4 cameraPosition; // xyz: eye position, world space
};

// `Gfx::Material::SurfaceConstants`, member for member: the base-colour factor (rgb) and opacity
// (a), a flag word whose `x` is "unlit", then the surface parameters - `x` metallic, `y` perceptual
// roughness, `z` normal scale. A `bool` cannot live in a uniform block, and a `uint4`/`float4` is
// the std140-friendly spelling of the flag and the three scalars.
struct SurfaceConstants {
    float4 baseColour;
    uint4 flags;
    float4 surfaceParameters;
};
[[vk::binding(1, 0)]] cbuffer Surface : register(b1) { SurfaceConstants surface; };

struct VsOutput {
    float4 position : SV_Position;
    float3 normal : TEXCOORD0;
    float4 colour : TEXCOORD1;
    float3 worldPosition : TEXCOORD2;
};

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

// A tangent frame derived from the normal, for meshes without a tangent stream. Picking the axis
// least aligned with the normal avoids the degenerate cross product; the reference lets a caller
// supply the tangent instead, and `shadingNormal`'s projection makes the two agree.
void tangentFrame(float3 n, out float3 tangent, out float3 bitangent) {
    const float3 helper = abs(n.y) < 0.999 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    tangent = normalize(cross(helper, n));
    bitangent = cross(n, tangent);
}

float4 main(VsOutput input) : SV_Target {
    // §3.3's albedo product: baseColourFactor x base-colour texture x vertex colour. There is no
    // texture yet, so this is the factor times the interpolated vertex colour.
    const float3 albedo = saturate(surface.baseColour.rgb * input.colour.rgb);
    const float opacity = saturate(surface.baseColour.a * input.colour.a);
    // Alpha test: an `AlphaTest` material writes depth and needs no order, but a rejected fragment
    // must not shade or write. `w` of surfaceParameters is the cutoff; `flags.y` enables the test.
    if (surface.flags.y != 0 && opacity < surface.surfaceParameters.w) {
        discard;
    }
    if (surface.flags.x != 0) {
        // KHR_materials_unlit: bypass the lighting entirely, which keeps its own colour in a scene
        // that has no light at all.
        return float4(albedo, opacity);
    }

    const float metallic = saturate(surface.surfaceParameters.x);
    const float roughness = surface.surfaceParameters.y;
    const float normalScale = surface.surfaceParameters.z;

    // The shading normal: the geometric normal tilted by a tangent-space sample. No normal-map
    // binding exists yet (the material texture bindings are the next step), so the sample is the
    // flat one and `normalScale` has nothing to scale - the TBN is built anyway, which is what
    // makes binding a map a texture fetch rather than a rewrite.
    const float3 n = normalize(input.normal);
    float3 tangent;
    float3 bitangent;
    tangentFrame(n, tangent, bitangent);
    const float2 tilt = float2(0.0, 0.0) * normalScale;
    const float3 sample = normalize(float3(tilt, 1.0));
    const float3 shadingN = normalize(tangent * sample.x + bitangent * sample.y + n * sample.z);

    const float3 l = normalize(lightDirection.xyz);
    const float3 v = normalize(cameraPosition.xyz - input.worldPosition);
    const float3 h = normalize(v + l);

    const float nDotL = saturate(dot(shadingN, l));
    const float nDotV = saturate(dot(shadingN, v));
    const float nDotH = saturate(dot(shadingN, h));
    const float vDotH = saturate(dot(v, h));
    const float alpha = ggxAlpha(roughness);
    const float3 f0 = lerp(kDielectricF0.xxx, albedo, metallic);

    // The ambient term is albedo * ambient without a 1/pi: it stands in for the integral over a
    // uniform environment, which is what makes a white surface in a white room return white.
    float3 radiance = albedo * (1.0 - metallic) * ambient.rgb;
    if (nDotL > 0.0 && nDotV > 0.0) {
        const float d = distributionGgx(nDotH, alpha);
        const float vis = visibilitySmithGgx(nDotV, nDotL, alpha);
        const float3 f = fresnelSchlick(vDotH, f0);
        const float3 specular = f * (d * vis);
        // (1 - F) is the energy split: what the specular lobe reflects is not re-emitted diffusely.
        const float3 diffuse =
            (1.0 - f) * (1.0 - metallic) * albedo * (kPiInverse * pow(nDotL, kLambertExponent));
        radiance += (diffuse + specular) * (nDotL * lightColour.rgb);
    }
    return float4(radiance, opacity);
}

