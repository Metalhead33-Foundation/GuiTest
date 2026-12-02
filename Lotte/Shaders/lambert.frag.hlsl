// Lambert, the first rung of the BRDF ladder (`docs/graphics/RENDERING_ROADMAP.md` §5.2).
//
// This is the transcription of `Lotte::Material::shade` (`Lotte/Material/LteShading.hpp`), and the
// two are compared by `UnitTests '[shading]'`: the reference's frozen rows pin the arithmetic, and
// the test parses this module's cross-compiled GLSL for `kPiInverse` and `kLambertExponent`, so
// editing one side without the other fails. Nothing here is a second shading model - step 3 of §7
// extends this file to Cook-Torrance GGX rather than adding another one.
//
// Linearity: the inputs are linear radiance, the output is linear radiance. Gamma, tonemap and
// dithering happen once, in the composite pass (`Gfx::ColorGradingPass`), never here.

[[vk::binding(0, 0)]] cbuffer FrameConstants : register(b0) {
    column_major float4x4 viewProjection;
    float4 lightDirection; // xyz: direction towards the light, world space
    float4 lightColour;    // rgb: radiance along lightDirection
    float4 ambient;        // rgb: radiance added regardless of orientation
};

// `Gfx::Material::SurfaceConstants`, member for member: the base-colour factor (rgb) and opacity
// (a), then a flag word whose `x` is "unlit". A `bool` cannot live in a uniform block, and a
// `uint4` is the std140-friendly spelling of one flag.
struct SurfaceConstants {
    float4 baseColour;
    uint4 flags;
};
[[vk::binding(1, 0)]] cbuffer Surface : register(b1) { SurfaceConstants surface; };

struct VsOutput {
    float4 position : SV_Position;
    float3 normal : TEXCOORD0;
    float4 colour : TEXCOORD1;
};

// 1/pi: Lambert's BRDF is albedo/pi, which is what makes a white surface under a uniform white
// environment return the environment's radiance instead of pi times it.
static const float kPiInverse = 0.3183098861837907;
// 1 is Lambert. Step 3 raises it (Phong) and replaces the whole term with GGX.
static const float kLambertExponent = 1.0;

float4 main(VsOutput input) : SV_Target {
    // §3.3's albedo product: baseColourFactor x base-colour texture x vertex colour. There is no
    // texture yet, so this is the factor times the interpolated vertex colour.
    const float3 albedo = surface.baseColour.rgb * input.colour.rgb;
    if (surface.flags.x != 0) {
        // KHR_materials_unlit: bypass the lighting entirely, which keeps its own colour in a scene
        // that has no light at all.
        return float4(albedo, surface.baseColour.a);
    }

    // The interpolated normal is not unit length, so it is normalized per fragment; the light
    // direction rides in unnormalized and is normalized here for the same reason.
    const float3 n = normalize(input.normal);
    const float3 l = normalize(lightDirection.xyz);
    const float cosine = saturate(dot(n, l));
    const float3 radiance =
        albedo * (kPiInverse * pow(cosine, kLambertExponent) * lightColour.rgb + ambient.rgb);
    return float4(radiance, surface.baseColour.a);
}
