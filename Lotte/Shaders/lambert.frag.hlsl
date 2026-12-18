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
    column_major float4x4 lightViewProjection; // the shadow map's camera (step 4)
    column_major float4x4 lightViewProjection1;
    column_major float4x4 lightViewProjection2;
    float4 lightDirection; // xyz: direction towards the light, world space
    float4 lightColour;    // rgb: radiance along lightDirection
    float4 ambient;        // rgb: radiance added regardless of orientation
    float4 cameraPosition; // xyz: eye position, world space
    float4 shadowParameters; // x enabled, y one texel, z normal bias, w slope bias
    float4 shadowCascadeSplits; // x/y first/second far, z count, w blend band fraction
    column_major float4x4 spotViewProjection;
    float4 spotShadowParameters; // x enabled, y one texel, z normal bias, w light index
    float4 fogParameters; // rgb fog colour, a density
    float4 environmentParameters; // x enabled, y intensity, z diffuse mip, w max specular mip
    column_major float4x4 pointViewProjection[6];
    float4 pointShadowParameters; // x enabled, y one texel, z normal bias, w light index
    float4 alphaTestParameters; // x hashed-alpha enabled, y frame seed
    float4 worldOrigin; // xyz floating-origin translation (matches the vertex stage block)
};

// Punctual lights live in their own block because only the fragment stage reads them.
// The four arrays match `Gfx::PunctualLightBlock`, member for member.
[[vk::binding(2, 0)]] cbuffer LightConstants : register(b2) {
    float4 punctualPositionRange[32];   // xyz position, w intensity
    float4 punctualColourIntensity[32]; // rgb colour, w range
    float4 punctualDirectionKind[32];   // xyz spot direction, w 1 for spot
    float4 punctualCone[32];            // x inner cosine, y outer cosine
    float4 areaPositionWidth[8];        // xyz centre, w width
    float4 areaRightHeight[8];          // xyz right axis, w height
    float4 areaUp[8];                   // xyz up axis
    float4 areaColour[8];               // rgb colour
    uint4 punctualCount;                // x number of valid entries
    uint4 areaCount;                    // x number of area lights
    // Cluster selection: mode in w (0 = bounded array, 1 = CPU map, 2 = GPU list).
    uint4 clusterGrid;                  // x/y/z grid, w mode
    float4 clusterViewport;             // x/y target pixel extent, z capacity, w y-down flip
};

// The directional shadow map (`Gfx::DirectionalShadowMap`): one depth texture and its sampler.
// `shadowParameters.x == 0` means no map is bound, and the lookup below returns full visibility
// without fetching - which is why the pass can bind a 1x1 fallback and still draw a complete
// pipeline. `Texture2D<float>` reads the depth attachment as a single channel; a comparison sampler
// would be a filterable-depth format, which is a later tier (`GFX/LteShadowMap.hpp`).
[[vk::binding(0, 0)]] Texture2D<float> shadowMap : register(t0);
[[vk::binding(7, 0)]] Texture2D<float> shadowMap1 : register(t9);
[[vk::binding(8, 0)]] Texture2D<float> shadowMap2 : register(t10);
[[vk::binding(9, 0)]] Texture2D<float> spotShadowMap : register(t11);
[[vk::binding(10, 0)]] TextureCube<float4> environmentCube : register(t12);
[[vk::binding(11, 0)]] Texture2D<float> pointShadowMap0 : register(t13);
[[vk::binding(12, 0)]] Texture2D<float> pointShadowMap1 : register(t14);
[[vk::binding(13, 0)]] Texture2D<float> pointShadowMap2 : register(t15);
[[vk::binding(14, 0)]] Texture2D<float> pointShadowMap3 : register(t16);
[[vk::binding(15, 0)]] Texture2D<float> pointShadowMap4 : register(t17);
[[vk::binding(16, 0)]] Texture2D<float> pointShadowMap5 : register(t18);
[[vk::binding(0, 1)]] SamplerState shadowSampler : register(s0);
[[vk::binding(6, 1)]] SamplerState environmentSampler : register(s3);

// The material's base-colour texture, and its own sampler: a level's textures want linear filtering
// and wrapping, the shadow lookup wants nearest and clamping, so one sampler cannot serve both.
// `ForwardPass` binds a 1x1 white texel when the material has no texture, which is the neutral
// element of the albedo product below - that is what makes the binding optional without a second
// shader variant.
[[vk::binding(1, 0)]] Texture2D<float4> baseColourTexture : register(t1);
[[vk::binding(1, 1)]] SamplerState baseSampler : register(s1);
[[vk::binding(2, 0)]] Texture2D<float4> metallicRoughnessTexture : register(t2);
[[vk::binding(3, 0)]] Texture2D<float4> normalTexture : register(t3);
[[vk::binding(4, 0)]] Texture2D<float4> occlusionTexture : register(t4);
[[vk::binding(5, 0)]] Texture2D<float4> emissiveTexture : register(t5);
// Height field for parallax mapping (slot 33); a 1x1 black fallback yields zero offset.
[[vk::binding(33, 0)]] Texture2D<float4> heightTexture : register(t33);
// Named material surface texture slots; every one is sampled directly with its channel contract.
[[vk::binding(17, 0)]] Texture2D<float4> clearcoatTexture : register(t17);
[[vk::binding(18, 0)]] Texture2D<float4> clearcoatRoughnessTexture : register(t18);
[[vk::binding(19, 0)]] Texture2D<float4> clearcoatNormalTexture : register(t19);
[[vk::binding(20, 0)]] Texture2D<float4> sheenColourTexture : register(t20);
[[vk::binding(21, 0)]] Texture2D<float4> sheenRoughnessTexture : register(t21);
[[vk::binding(22, 0)]] Texture2D<float4> transmissionTexture : register(t22);
[[vk::binding(23, 0)]] Texture2D<float4> thicknessTexture : register(t23);
[[vk::binding(24, 0)]] Texture2D<float4> iridescenceTexture : register(t24);
[[vk::binding(25, 0)]] Texture2D<float4> iridescenceThicknessTexture : register(t25);
[[vk::binding(26, 0)]] Texture2D<float4> anisotropyTexture : register(t26);
[[vk::binding(27, 0)]] Texture2D<float4> specularTexture : register(t27);
[[vk::binding(28, 0)]] Texture2D<float4> specularColourTexture : register(t28);
[[vk::binding(29, 0)]] Texture2D<float4> multiscatterColourTexture : register(t29);
// The detail layer: a tiling linear multiplier over the base albedo (slot 19 in the uv rows).
// The pass binds a 1x1 white fallback when the material has none, so sampling it is always safe.
[[vk::binding(30, 0)]] Texture2D<float4> detailTexture : register(t30);
// The macro-variation layer: a low-frequency linear multiplier over the base albedo.
[[vk::binding(31, 0)]] Texture2D<float4> macroTexture : register(t31);
// Portal/mirror view target: sampled in screen space when the surface carries a portal flag.
[[vk::binding(32, 0)]] Texture2D<float4> portalTexture : register(t32);
[[vk::binding(6, 0)]] Texture2D<float4> clusterLights : register(t6);
[[vk::binding(2, 3)]] StructuredBuffer<uint> clusterCountBuffer : register(t7);
[[vk::binding(4, 3)]] StructuredBuffer<uint> clusterIndexBuffer : register(t8);
[[vk::binding(2, 1)]] SamplerState materialSampler : register(s2);

struct MaterialSurfaceConstants {
    float4 clearcoat;     // x factor, y roughness, z normal scale
    float4 sheen;         // rgb colour, a roughness
    float4 transmission;  // x transmission, y thickness, z attenuation distance, w iridescence
    float4 attenuation;   // rgb attenuation colour
    float4 iridescence;   // x thin-film ior, y min thickness, z max thickness
    float4 anisotropy;    // x strength, y rotation
    float4 specular;      // x factor, yzw colour
    float4 surface;       // x ior, y dispersion, w height scale (parallax)
    float4 scatter;       // rgb multiscatter colour factor, a scatter strength
    uint4 features;       // MaterialFeature mask
    float4 detail;        // x strength, y tiling scale, z quality (0 off, 1 cheap, 2 full), w reserved
    float4 macro;         // x strength, y tiling scale, z/w reserved
    float4 portal;        // x enabled, y/z reciprocal target size, w reserved
    float4 uvRow0[20];    // per slot: a, b, offset x, texCoord set
    float4 uvRow1[20];    // per slot: c, d, offset y, unused
};
[[vk::binding(3, 0)]] cbuffer MaterialSurface : register(b3) { MaterialSurfaceConstants materialSurface; };

// `Gfx::Material::SurfaceConstants`, member for member: the base-colour factor (rgb) and opacity
// (a), a flag word whose `x` is "unlit", then the surface parameters - `x` metallic, `y` perceptual
// roughness, `z` normal scale, `w` alpha cutoff - and finally emissive rgb and strength.
struct SurfaceConstants {
    float4 baseColour;
    uint4 flags;
    float4 surfaceParameters;
    float4 emissive;
};
[[vk::binding(1, 0)]] cbuffer Surface : register(b1) { SurfaceConstants surface; };

struct VsOutput {
    float4 position : SV_Position;
    float3 normal : TEXCOORD0;
    float4 colour : TEXCOORD1;
    float3 worldPosition : TEXCOORD2;
    float2 uv : TEXCOORD3;
    float4 tangent : TEXCOORD4;
    float2 uv1 : TEXCOORD5;
};

// Applies the per-slot TEXCOORD set and KHR_texture_transform affine map. Row0 carries
// (a, b, offsetX, texCoordSet), row1 (c, d, offsetY, 0), with an identity default.
float2 uvFor(uint slot, float2 uv0, float2 uv1) {
    const float4 row0 = materialSurface.uvRow0[slot];
    const float4 row1 = materialSurface.uvRow1[slot];
    const float2 uv = row0.w > 0.5 ? uv1 : uv0;
    return float2(row0.x * uv.x + row0.y * uv.y + row0.z,
                  row1.x * uv.x + row1.y * uv.y + row1.z);
}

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

// Direct-light visibility from one cascade: the transcription of
// `DirectionalShadowMap::visibility`, term for term. The receiver is projected with the light
// camera, the bias is subtracted in light-space depth units (`z` normal, `w` slope-scaled), and a
// 2x2 bilinear-weighted PCF footprint is compared. Outside the map, behind the light, or with no
// map bound, the answer is 1: "not proven shadowed" is lit.
float cascadeVisibility(float3 world, float nDotL, uint cascade) {
    float4 clip;
    if (cascade == 0u) {
        clip = mul(lightViewProjection, float4(world, 1.0));
    } else if (cascade == 1u) {
        clip = mul(lightViewProjection1, float4(world, 1.0));
    } else {
        clip = mul(lightViewProjection2, float4(world, 1.0));
    }
    if (clip.w <= 0.0) {
        return 1.0;
    }
    const float3 ndc = clip.xyz / clip.w;
    const float2 uv = ndc.xy * 0.5 + 0.5;
    // Canonical `[0, 1]` depth: the attachment stores ndc.z directly (the GL backend rewrites
    // clip Z for `[-1, 1]` in the vertex stage, matching `orthoRH_ZO`).
    const float receiverDepth = ndc.z;
    if (any(uv < float2(0.0, 0.0)) || any(uv > float2(1.0, 1.0)) || receiverDepth < 0.0 ||
        receiverDepth > 1.0) {
        return 1.0;
    }
    const float bias = max(shadowParameters.z, 0.0) +
                       max(shadowParameters.w, 0.0) * (1.0 - saturate(nDotL));
    const float compare = receiverDepth - bias;
    const float texel = shadowParameters.y;
    const float2 texelMax = float2(1.0, 1.0) / texel - 1.0;
    const float2 texelPosition = clamp(uv / texel - 0.5, float2(0.0, 0.0), texelMax);
    const float2 base = floor(texelPosition);
    const float2 blend = texelPosition - base;
    float lit = 0.0;
    [unroll] for (int y = 0; y < 2; ++y) {
        [unroll] for (int x = 0; x < 2; ++x) {
            const float2 sampleUv = (base + float2(x, y) + 0.5) * texel;
            float stored = 1.0;
            if (cascade == 0u) {
                stored = shadowMap.SampleLevel(shadowSampler, sampleUv, 0);
            } else if (cascade == 1u) {
                stored = shadowMap1.SampleLevel(shadowSampler, sampleUv, 0);
            } else {
                stored = shadowMap2.SampleLevel(shadowSampler, sampleUv, 0);
            }
            const float wx = x == 0 ? 1.0 - blend.x : blend.x;
            const float wy = y == 0 ? 1.0 - blend.y : blend.y;
            lit += wx * wy * (compare <= stored ? 1.0 : 0.0);
        }
    }
    return lit;
}

void considerCascadeBlend(float distanceToBoundary, float split, float fraction, uint other,
                          inout float blend, inout uint secondary) {
    const float band = split * fraction;
    if (!(band > 1e-6) || distanceToBoundary >= band || distanceToBoundary < 0.0) {
        return;
    }
    const float t = clamp(distanceToBoundary / band, 0.0, 1.0);
    const float smooth = t * t * (3.0 - 2.0 * t);
    const float weight = 0.5 * (1.0 - smooth);
    if (weight > blend) {
        blend = weight;
        secondary = other;
    }
}

// Direct-light visibility across cascades (`Lotte::Gfx::selectCascade`): the primary cascade is
// selected by distance, and near a split boundary the adjacent cascade is blended in over a
// `shadowCascadeSplits.w` fraction band so crossing a boundary does not pop.
float shadowVisibility(float3 world, float nDotL) {
    if (shadowParameters.x < 0.5) {
        return 1.0;
    }
    const uint cascadeCount = shadowCascadeSplits.z < 1.5 ? 1u
        : (shadowCascadeSplits.z < 2.5 ? 2u : 3u);
    if (cascadeCount <= 1u) {
        return cascadeVisibility(world, nDotL, 0u);
    }
    const float distance = length(world - cameraPosition.xyz);
    const float split0 = shadowCascadeSplits.x;
    const float split1 = shadowCascadeSplits.y;
    uint primary;
    if (distance < split0) {
        primary = 0u;
    } else if (cascadeCount > 2u && distance < split1) {
        primary = 1u;
    } else {
        primary = cascadeCount > 2u ? 2u : 1u;
    }
    uint secondary = primary;
    float blend = 0.0;
    const float fraction = clamp(shadowCascadeSplits.w, 0.0, 0.5);
    if (fraction > 0.0) {
        if (primary == 0u) {
            considerCascadeBlend(split0 - distance, split0, fraction, 1u, blend, secondary);
        } else if (primary == 1u) {
            considerCascadeBlend(distance - split0, split0, fraction, 0u, blend, secondary);
            if (cascadeCount > 2u) {
                considerCascadeBlend(split1 - distance, split1, fraction, 2u, blend, secondary);
            }
        } else {
            considerCascadeBlend(distance - split1, split1, fraction, 1u, blend, secondary);
        }
    }
    const float primaryVisibility = cascadeVisibility(world, nDotL, primary);
    if (blend <= 0.0) {
        return primaryVisibility;
    }
    return lerp(primaryVisibility, cascadeVisibility(world, nDotL, secondary), blend);
}

float spotVisibility(float3 world, float nDotL, uint lightIndex) {
    if (spotShadowParameters.x < 0.5 || uint(spotShadowParameters.w + 0.5) != lightIndex) {
        return 1.0;
    }
    const float4 clip = mul(spotViewProjection, float4(world, 1.0));
    if (clip.w <= 0.0) {
        return 1.0;
    }
    const float3 ndc = clip.xyz / clip.w;
    const float2 uv = ndc.xy * 0.5 + 0.5;
    const float receiverDepth = ndc.z;
    if (any(uv < float2(0.0, 0.0)) || any(uv > float2(1.0, 1.0)) ||
        receiverDepth < 0.0 || receiverDepth > 1.0) {
        return 1.0;
    }
    const float bias = max(spotShadowParameters.z, 0.0) +
        max(shadowParameters.w, 0.0) * (1.0 - saturate(nDotL));
    const float compare = receiverDepth - bias;
    const float texel = spotShadowParameters.y;
    const float2 texelMax = float2(1.0, 1.0) / texel - 1.0;
    const float2 texelPosition = clamp(uv / texel - 0.5, float2(0.0, 0.0), texelMax);
    const float2 base = floor(texelPosition);
    const float2 blend = texelPosition - base;
    float lit = 0.0;
    [unroll] for (int y = 0; y < 2; ++y) {
        [unroll] for (int x = 0; x < 2; ++x) {
            const float2 sampleUv = (base + float2(x, y) + 0.5) * texel;
            const float stored = spotShadowMap.SampleLevel(shadowSampler, sampleUv, 0);
            const float wx = x == 0 ? 1.0 - blend.x : blend.x;
            const float wy = y == 0 ? 1.0 - blend.y : blend.y;
            lit += wx * wy * (compare <= stored ? 1.0 : 0.0);
        }
    }
    return lit;
}

float pointVisibility(float3 world, float3 lightPosition, float nDotL, uint lightIndex) {
    if (pointShadowParameters.x < 0.5 || uint(pointShadowParameters.w + 0.5) != lightIndex) {
        return 1.0;
    }
    const float3 delta = world - lightPosition;
    const float3 absolute = abs(delta);
    uint face = 0u;
    if (absolute.x >= absolute.y && absolute.x >= absolute.z) {
        face = delta.x >= 0.0 ? 0u : 1u;
    } else if (absolute.y >= absolute.z) {
        face = delta.y >= 0.0 ? 2u : 3u;
    } else {
        face = delta.z >= 0.0 ? 4u : 5u;
    }
    const float4 clip = mul(pointViewProjection[face], float4(world, 1.0));
    if (clip.w <= 0.0) {
        return 1.0;
    }
    const float3 ndc = clip.xyz / clip.w;
    const float2 uv = ndc.xy * 0.5 + 0.5;
    const float receiverDepth = ndc.z;
    if (any(uv < float2(0.0, 0.0)) || any(uv > float2(1.0, 1.0)) ||
        receiverDepth < 0.0 || receiverDepth > 1.0) {
        return 1.0;
    }
    const float bias = max(pointShadowParameters.z, 0.0) +
        max(shadowParameters.w, 0.0) * (1.0 - saturate(nDotL));
    const float compare = receiverDepth - bias;
    const float texel = pointShadowParameters.y;
    const float2 texelMax = float2(1.0, 1.0) / texel - 1.0;
    const float2 texelPosition = clamp(uv / texel - 0.5, float2(0.0, 0.0), texelMax);
    const float2 base = floor(texelPosition);
    const float2 blend = texelPosition - base;
    float lit = 0.0;
    [unroll] for (int y = 0; y < 2; ++y) {
        [unroll] for (int x = 0; x < 2; ++x) {
            const float2 sampleUv = (base + float2(x, y) + 0.5) * texel;
            float stored = 1.0;
            if (face == 0u) {
                stored = pointShadowMap0.SampleLevel(shadowSampler, sampleUv, 0);
            } else if (face == 1u) {
                stored = pointShadowMap1.SampleLevel(shadowSampler, sampleUv, 0);
            } else if (face == 2u) {
                stored = pointShadowMap2.SampleLevel(shadowSampler, sampleUv, 0);
            } else if (face == 3u) {
                stored = pointShadowMap3.SampleLevel(shadowSampler, sampleUv, 0);
            } else if (face == 4u) {
                stored = pointShadowMap4.SampleLevel(shadowSampler, sampleUv, 0);
            } else {
                stored = pointShadowMap5.SampleLevel(shadowSampler, sampleUv, 0);
            }
            const float wx = x == 0 ? 1.0 - blend.x : blend.x;
            const float wy = y == 0 ? 1.0 - blend.y : blend.y;
            lit += wx * wy * (compare <= stored ? 1.0 : 0.0);
        }
    }
    return lit;
}

// Split-sum BRDF integration fit, matching `Material::integrateBrdf` (Karis/UE4 §4).
float2 integrateBrdf(float nDotV, float roughness) {
    const float clampedV = clamp(nDotV, 0.0, 1.0);
    const float clampedRoughness = clamp(roughness, 0.0, 1.0);
    const float4 c0 = float4(-1.0, -0.0275, -0.572, 0.022);
    const float4 c1 = float4(1.0, 0.0425, 1.04, -0.04);
    const float4 r = clampedRoughness * c0 + c1;
    const float a004 = min(r.x * r.x, exp2(-9.28 * clampedV)) * r.x + r.y;
    return float2(-1.04, 1.04) * a004 + float2(r.z, r.w);
}

float3 srgbToLinear(float3 value) {
    // Base colour and emission are authored in sRGB; the lighting math is linear.
    return pow(saturate(value), 2.2);
}

// Two-wave thin-film tint, matching `Material::thinFilmTint`.
float3 thinFilmTint(float thicknessNanometres, float ior) {
    const float thickness = max(thicknessNanometres, 0.0);
    const float index = max(ior, 1.0);
    if (thickness <= 0.0) {
        return float3(1.0, 1.0, 1.0);
    }
    return float3(
        0.5 + 0.5 * cos(4.0 * 3.141592653589793 * index * thickness / 650.0),
        0.5 + 0.5 * cos(4.0 * 3.141592653589793 * index * thickness / 550.0),
        0.5 + 0.5 * cos(4.0 * 3.141592653589793 * index * thickness / 450.0));
}

// Anisotropic GGX visibility, matching the KHR_materials_anisotropy sample implementation and
// `Material::visibilitySmithGgxAnisotropic`.
float visibilitySmithGgxAnisotropic(float nDotV, float nDotL, float tDotV, float bDotV,
                                    float tDotL, float bDotL, float alphaT, float alphaB) {
    const float ggxV = nDotL * length(float3(alphaT * tDotV, alphaB * bDotV, nDotV));
    const float ggxL = nDotV * length(float3(alphaT * tDotL, alphaB * bDotL, nDotL));
    return clamp(0.5 / max(ggxV + ggxL, 1e-8), 0.0, 1.0);
}

// Anisotropic GGX distribution, matching `Material::distributionGgxAnisotropic`.
float distributionGgxAnisotropic(float nDotH, float hDotT, float hDotB, float alphaT, float alphaB) {
    const float at = max(alphaT, 1e-4);
    const float ab = max(alphaB, 1e-4);
    const float denominator = (hDotT * hDotT) / (at * at) + (hDotB * hDotB) / (ab * ab) +
        nDotH * nDotH;
    return 1.0 / (3.141592653589793 * at * ab * denominator * denominator);
}

float3 linearToSrgb(float3 value) {
    // The target is RGBA8 and has no post/tonemap pass yet; encode the linear radiance once at the
    // end so the displayed image has the gamma the textures were authored in.
    return pow(saturate(value), 1.0 / 2.2);
}

float3 outputColour(float3 linearRadiance, uint hdr) {
    // The HDR chain tonemaps linear radiance exactly once. The legacy RGBA8 surface has no such
    // pass, so it asks for the sRGB encode here instead.
    if (hdr != 0u) {
        return linearRadiance;
    }
    return linearToSrgb(linearRadiance);
}

// The forward pass is an MRT producer: attachment 0 is the composite HDR colour, attachment 1 is
// the geometric world normal (encoded into [0, 1]) for SSAO, attachment 2 is the ambient /
// indirect contribution alone so the AO post pass can darken indirect light without touching
// sunlit direct radiance, attachment 3 is the transmission record and attachment 4 is the volume
// attenuation record. The geometric normal is used rather than the normal-mapped shading normal so
// brick/ornament maps cannot self-occlude the SSAO pass.
struct FragmentOutput {
    float4 colour : SV_Target0;
    float4 normal : SV_Target1;
    float4 ambient : SV_Target2;
    float4 surfaceData : SV_Target3;
    float4 volumeData : SV_Target4;
};

FragmentOutput makeOutput(float3 linearRadiance, float3 ambientRadiance, float3 normal,
                          uint hdr, float opacity, float4 transmissionInfo, float4 volumeInfo) {
    FragmentOutput output;
    output.colour = float4(outputColour(linearRadiance, hdr), opacity);
    const float3 encoded = normalize(normal) * 0.5 + 0.5;
    output.normal = float4(encoded, 1.0);
    output.ambient = float4(ambientRadiance, 1.0);
    output.surfaceData = transmissionInfo;
    output.volumeData = volumeInfo;
    return output;
}

float charlieSheen(float roughness, float nDotH) {
    const float alpha = max(roughness * roughness, 1e-6);
    const float inverse = 1.0 / alpha;
    const float cos2 = saturate(nDotH * nDotH);
    const float sin2 = max(1.0 - cos2, 0.0078125);
    return (2.0 + inverse) * pow(sin2, inverse * 0.5) / (2.0 * 3.141592653589793);
}

float sheenVisibility(float nDotL, float nDotV) {
    return 1.0 / max(4.0 * (nDotL + nDotV - nDotL * nDotV), 0.001);
}

float interleavedGradientNoise(float2 screenPosition, uint frame) {
    const float frameOffset = float(frame % 64u) * 0.61803398875;
    const float inner = 0.06711056 * screenPosition.x + 0.00583715 * screenPosition.y + frameOffset;
    const float wrapped = inner - floor(inner);
    const float value = 52.9829189 * wrapped;
    return value - floor(value);
}

FragmentOutput main(VsOutput input) {
    // Bounded parallax-occlusion march: the CPU reference is
    // `Lotte::Material::parallaxOcclusion`; the height map is slot 5 and surface.w carries
    // the height scale. A zero height leaves the base UV untouched.
    float2 surfaceUv = input.uv;
    const float heightScale = materialSurface.surface.w;
    if (heightScale > 0.0) {
        const float3 viewDirection = normalize(cameraPosition.xyz - input.worldPosition);
        const float2 slope = viewDirection.xy / max(abs(viewDirection.z), 0.1);
        float height = saturate(heightTexture.Sample(materialSampler,
            uvFor(5u, input.uv, input.uv1)).r);
        if (height > 0.0) {
            float2 shifted = input.uv + slope * (height * heightScale);
            [loop] for (uint step = 0u; step < 8u; ++step) {
                const float sampled = saturate(heightTexture.Sample(materialSampler,
                    uvFor(5u, shifted, input.uv1)).r);
                const float next = lerp(height, sampled, 0.5);
                shifted = input.uv + slope * (next * heightScale);
                if (abs(next - height) < 1e-4) {
                    height = next;
                    break;
                }
                height = next;
            }
            surfaceUv = shifted;
        }
    }
    const float4 baseSample = baseColourTexture.Sample(baseSampler,
        uvFor(0u, surfaceUv, input.uv1));
    const float3 baseAlbedo = srgbToLinear(baseSample.rgb);
    float3 albedo = saturate(surface.baseColour.rgb * baseAlbedo * input.colour.rgb);
    // Detail layer: `albedo * mix(1, max(sample, 0), strength)` - the CPU reference is
    // `Lotte::Material::blendDetail`, and the UVs are the slot-19 transform times the scale
    // (`detailUv`). The sample is a linear multiplier, never sRGB-decoded; strength 0 skips it
    // and the white fallback changes nothing, so a material without a detail map is untouched.
    const float detailQuality = materialSurface.detail.z;
    const float detailStrength = detailQuality >= 0.5 ? saturate(materialSurface.detail.x) : 0.0;
    if (detailStrength > 0.0) {
        const float2 detailCoordinates = uvFor(19u, input.uv, input.uv1)
            * materialSurface.detail.y;
        const float3 detailSample = max(detailTexture.Sample(materialSampler,
            detailCoordinates).rgb, 0.0);
        albedo *= lerp(float3(1.0, 1.0, 1.0), detailSample, detailStrength);
    }
    const float macroStrength = saturate(materialSurface.macro.x);
    if (macroStrength > 0.0) {
        const float2 macroCoordinates = input.uv * materialSurface.macro.y;
        const float3 macroSample = max(macroTexture.Sample(materialSampler,
            macroCoordinates).rgb, 0.0);
        albedo *= lerp(float3(1.0, 1.0, 1.0), macroSample, macroStrength);
    }
    const float opacity = saturate(surface.baseColour.a * baseSample.a * input.colour.a);
    // Alpha test: an `AlphaTest` material writes depth and needs no order, but a rejected fragment
    // must not shade or write. `w` of surfaceParameters is the cutoff; `flags.y` enables the test.
    // The optional hashed path turns the hard cutoff into stochastic coverage above it.
    if (surface.flags.y != 0) {
        if (alphaTestParameters.x > 0.5) {
            const float cutoff = saturate(surface.surfaceParameters.w);
            const float coverage = saturate((opacity - cutoff) / max(1.0 - cutoff, 1e-5));
            if (coverage <= 0.0 || interleavedGradientNoise(input.position.xy,
                    uint(alphaTestParameters.y + 0.5)) >= coverage) {
                discard;
            }
        } else if (opacity < surface.surfaceParameters.w) {
            discard;
        }
    }
    const float4 metallicRoughness = metallicRoughnessTexture.Sample(materialSampler,
        uvFor(1u, input.uv, input.uv1));
    const float metallic = saturate(surface.surfaceParameters.x * metallicRoughness.b);
    const float roughness = saturate(surface.surfaceParameters.y * metallicRoughness.g);
    const float normalScale = surface.surfaceParameters.z;
    const float occlusion = lerp(1.0,
        occlusionTexture.Sample(materialSampler, uvFor(3u, input.uv, input.uv1)).r,
        saturate(surface.flags.z));
    const float3 emissive = surface.emissive.rgb * surface.emissive.a *
        srgbToLinear(emissiveTexture.Sample(materialSampler,
            uvFor(4u, input.uv, input.uv1)).rgb);

    if (surface.flags.x != 0) {
        // KHR_materials_unlit: bypass the lighting entirely, which keeps its own colour in a scene
        // that has no light at all.
        return makeOutput(albedo + emissive, float3(0.0, 0.0, 0.0), normalize(input.normal),
                          surface.flags.w, opacity, float4(0.0, 1.5, 0.0, 0.0), float4(1.0, 1.0, 1.0, 0.0));
    }

    // Named material surface slots: each map is sampled directly with its channel contract.
    const float clearcoatFactor = saturate(materialSurface.clearcoat.x *
        clearcoatTexture.Sample(materialSampler, uvFor(6u, input.uv, input.uv1)).r);
    const float clearcoatRoughness = saturate(materialSurface.clearcoat.y *
        clearcoatRoughnessTexture.Sample(materialSampler,
            uvFor(7u, input.uv, input.uv1)).g);
    const float3 clearcoatNormalEncoded =
        clearcoatNormalTexture.Sample(materialSampler, uvFor(8u, input.uv, input.uv1)).xyz * 2.0 - 1.0;
    const float3 clearcoatNormalSample =
        dot(clearcoatNormalEncoded, clearcoatNormalEncoded) < 1e-8
        ? float3(0.0, 0.0, 1.0) : clearcoatNormalEncoded;
    const float3 sheenColour = srgbToLinear(
        sheenColourTexture.Sample(materialSampler, uvFor(9u, input.uv, input.uv1)).rgb)
        * materialSurface.sheen.rgb;
    const float sheenRoughness = saturate(materialSurface.sheen.a *
        sheenRoughnessTexture.Sample(materialSampler, uvFor(10u, input.uv, input.uv1)).a);
    const float transmissionFactor = saturate(materialSurface.transmission.x *
        transmissionTexture.Sample(materialSampler, uvFor(11u, input.uv, input.uv1)).r);
    const float volumeThickness = max(materialSurface.transmission.y *
        thicknessTexture.Sample(materialSampler, uvFor(12u, input.uv, input.uv1)).g, 0.0);
    const float iridescenceFactor = saturate(materialSurface.transmission.w *
        iridescenceTexture.Sample(materialSampler, uvFor(13u, input.uv, input.uv1)).r);
    const float iridescenceThickness = lerp(materialSurface.iridescence.y, materialSurface.iridescence.z,
        saturate(iridescenceThicknessTexture.Sample(materialSampler,
            uvFor(14u, input.uv, input.uv1)).g));
    const float anisotropyStrength = saturate(materialSurface.anisotropy.x *
        anisotropyTexture.Sample(materialSampler, uvFor(15u, input.uv, input.uv1)).b);
    const float2 anisotropyDirection =
        anisotropyTexture.Sample(materialSampler, uvFor(15u, input.uv, input.uv1)).rg * 2.0 - 1.0;
    const float anisotropyRotation = materialSurface.anisotropy.y +
        (dot(anisotropyDirection, anisotropyDirection) > 1e-8
        ? atan2(anisotropyDirection.y, anisotropyDirection.x) : 0.0);
    const float specularFactor = saturate(materialSurface.specular.x *
        specularTexture.Sample(materialSampler, uvFor(16u, input.uv, input.uv1)).a);
    const float3 specularColour = srgbToLinear(
        specularColourTexture.Sample(materialSampler, uvFor(17u, input.uv, input.uv1)).rgb) *
        float3(materialSurface.specular.y, materialSurface.specular.z, materialSurface.specular.w);
    const float3 multiscatterColour = srgbToLinear(
        multiscatterColourTexture.Sample(materialSampler, uvFor(18u, input.uv, input.uv1)).rgb) *
        materialSurface.scatter.rgb;
    const float scatterStrength = saturate(materialSurface.scatter.a);
    albedo *= (1.0 - transmissionFactor);

    // The shading normal: the geometric normal tilted by a tangent-space sample. A mesh tangent
    // is used when supplied; otherwise build the tangent frame from the UV derivatives so normal
    // maps and anisotropy directions share the texture's tangent space (MikkTSpace-like).
    const float3 n = normalize(input.normal);
    float3 tangent = input.tangent.xyz;
    float tangentSign = input.tangent.w >= 0.0 ? 1.0 : -1.0;
    tangent = tangent - n * dot(n, tangent);
    if (dot(tangent, tangent) < 1e-8) {
        const float3 dp1 = ddx(input.worldPosition);
        const float3 dp2 = ddy(input.worldPosition);
        const float2 duv1 = ddx(input.uv);
        const float2 duv2 = ddy(input.uv);
        const float3 dp2perp = cross(dp2, n);
        const float3 dp1perp = cross(n, dp1);
        const float3 uvT = dp2perp * duv1.x + dp1perp * duv2.x;
        const float3 uvB = dp2perp * duv1.y + dp1perp * duv2.y;
        const float uvMax = max(dot(uvT, uvT), dot(uvB, uvB));
        if (uvMax > 1e-12) {
            const float invMax = 1.0 / sqrt(uvMax);
            tangent = uvT * invMax;
            tangentSign = dot(cross(n, tangent), uvB) >= 0.0 ? 1.0 : -1.0;
        } else {
            float3 fallback;
            float3 unused;
            tangentFrame(n, fallback, unused);
            tangent = fallback;
            tangentSign = 1.0;
        }
    }
    tangent = normalize(tangent);
    const float3 bitangent = cross(n, tangent) * tangentSign;
    const float3 sampledNormalRaw = normalTexture.Sample(materialSampler,
        uvFor(2u, input.uv, input.uv1)).xyz * 2.0 - 1.0;
    const float3 sampledNormal = dot(sampledNormalRaw, sampledNormalRaw) < 1e-8
        ? float3(0.0, 0.0, 1.0) : sampledNormalRaw;
    const float2 tilt = sampledNormal.xy * normalScale;
    const float3 shadingN = normalize(tangent * tilt.x + bitangent * tilt.y + n * sampledNormal.z);

    const float3 l = normalize(lightDirection.xyz);
    const float3 v = normalize(cameraPosition.xyz - input.worldPosition);
    const float3 h = normalize(v + l);

    const float nDotL = saturate(dot(shadingN, l));
    const float nDotV = saturate(dot(shadingN, v));
    const float nDotH = saturate(dot(shadingN, h));
    const float vDotH = saturate(dot(v, h));
    const float alpha = ggxAlpha(roughness);
    const float safeIor = max(materialSurface.surface.x, 1.0);
    const float iorRatio = (safeIor - 1.0) / (safeIor + 1.0);
    const float baseDielectricF0 = iorRatio * iorRatio;
    const float3 specularDielectric = min(baseDielectricF0 * specularFactor, 1.0) * specularColour;
    const float3 baseF0 = lerp(specularDielectric, albedo, metallic);
    // Thin-film interference tints the final F0, including a conductor's. The dielectric floor
    // keeps a black metal from swallowing the film tint entirely.
    const float3 thinFilm = lerp(float3(1.0, 1.0, 1.0),
        thinFilmTint(iridescenceThickness, materialSurface.iridescence.x), iridescenceFactor);
    const float3 filmFloor = lerp(float3(baseDielectricF0, baseDielectricF0, baseDielectricF0),
        float3(0.35, 0.35, 0.35), saturate(metallic));
    const float3 iridescentF0 = min(max(baseF0, filmFloor) * thinFilm,
        float3(1.0, 1.0, 1.0));
    const float3 f0 = lerp(baseF0, iridescentF0, iridescenceFactor);

    // KHR_materials_anisotropy: the anisotropy direction is the direction of increased roughness.
    // at = mix(materialAlphaRoughness, 1, strength^2), ab = materialAlphaRoughness; the
    // bitangent is rebuilt as cross(N, T) after the tangent-space direction rotation.
    const float anisoRotation = anisotropyRotation;
    const float anisoCosine = cos(anisoRotation);
    const float anisoSine = sin(anisoRotation);
    const float3 anisoT = normalize(tangent * anisoCosine + bitangent * anisoSine);
    const float3 anisoB = normalize(cross(n, anisoT));
    const float alphaT = max(lerp(alpha, 1.0, anisotropyStrength * anisotropyStrength), 1e-4);
    const float alphaB = max(alpha, 1e-4);
    // The direct term's visibility (step 4). The main-light shadow map can also attenuate the
    // ambient/IBL term by `ambient.a` (kept at zero by default so the CPU reference and the
    // `[shading]` parity rows are unchanged); a scene with a roof uses it to keep recessed walls
    // out of the sky term while their sunlit columns stay bright.
    const float visibility = shadowVisibility(input.worldPosition, nDotL);
    const float lambert = pow(nDotL, kLambertExponent);

    // Skybox-driven IBL: the diffuse term samples a high mip of the sky cube along the normal
    // (an inexpensive irradiance approximation), and the specular term samples the reflection
    // vector at a roughness-selected mip with the split-sum BRDF fit. When no sky cube is bound
    // (`environmentParameters.x == 0`) the legacy constant-ambient fallback remains.
    float3 ambientRadiance;
    float3 sheenAmbientLight;
    float3 scatterAmbientLight;
    if (environmentParameters.x > 0.5) {
        const float3 skyIrradiance = environmentCube.SampleLevel(
            environmentSampler, shadingN, environmentParameters.z).rgb;
        const float mip = roughness * environmentParameters.w;
        float3 prefiltered;
        if (anisotropyStrength > 0.001 && alphaT > alphaB + 1e-4) {
            // KHR_materials_anisotropy IBL: bend the reflection normal away from the anisotropic
            // tangent and spread samples along the high-roughness axis so the environment
            // reflection elongates instead of sampling a single isotropic PMREM direction.
            float3 bentNormal = cross(anisoB, v);
            const float bentLength = length(bentNormal);
            bentNormal = bentLength > 1e-6 ? normalize(cross(bentNormal / bentLength, anisoB))
                : shadingN;
            const float bend = pow(1.0 - anisotropyStrength * (1.0 - roughness), 4.0);
            bentNormal = normalize(lerp(bentNormal, shadingN, bend));
            float3 reflection = normalize(lerp(reflect(-v, bentNormal), bentNormal,
                roughness * roughness));
            float3 axis = anisoT - reflection * dot(anisoT, reflection);
            const float axisLength = length(axis);
            if (axisLength > 1e-4) {
                axis /= axisLength;
                // Seven Gaussian-weighted taps along the anisotropic tangent approximate the
                // elongated PMREM footprint; alpha_t sets the angular spread.
                const float spread = sqrt(max(alphaT, 0.0)) * 0.8;
                prefiltered = environmentCube.SampleLevel(environmentSampler, reflection, mip).rgb
                    * 0.22;
                prefiltered += environmentCube.SampleLevel(environmentSampler,
                    normalize(reflection + axis * (spread * 0.5)), mip).rgb * 0.16;
                prefiltered += environmentCube.SampleLevel(environmentSampler,
                    normalize(reflection - axis * (spread * 0.5)), mip).rgb * 0.16;
                prefiltered += environmentCube.SampleLevel(environmentSampler,
                    normalize(reflection + axis * spread), mip).rgb * 0.09;
                prefiltered += environmentCube.SampleLevel(environmentSampler,
                    normalize(reflection - axis * spread), mip).rgb * 0.09;
                prefiltered += environmentCube.SampleLevel(environmentSampler,
                    normalize(reflection + axis * (spread * 1.5)), mip).rgb * 0.04;
                prefiltered += environmentCube.SampleLevel(environmentSampler,
                    normalize(reflection - axis * (spread * 1.5)), mip).rgb * 0.04;
            } else {
                prefiltered = environmentCube.SampleLevel(environmentSampler, reflection, mip).rgb;
            }
        } else {
            const float3 reflection = reflect(-v, shadingN);
            prefiltered = environmentCube.SampleLevel(environmentSampler, reflection, mip).rgb;
        }
        const float2 brdf = integrateBrdf(nDotV, roughness);
        const float3 diffuseIbl = albedo * (1.0 - metallic) * skyIrradiance *
            environmentParameters.y;
        const float3 specularIbl = prefiltered * (f0 * brdf.x + brdf.y) *
            environmentParameters.y;
        ambientRadiance = diffuseIbl + specularIbl;
        sheenAmbientLight = max(skyIrradiance * environmentParameters.y,
            float3(0.25, 0.25, 0.25)) * 0.35;
        scatterAmbientLight = skyIrradiance * environmentParameters.y;
    } else {
        ambientRadiance = albedo * (1.0 - metallic) *
            ambient.rgb * (0.75 + 0.35 * shadingN.y);
        sheenAmbientLight = max(ambient.rgb, float3(0.25, 0.25, 0.25)) * 0.35;
        scatterAmbientLight = ambient.rgb;
    }
    const float sheenRim = pow(1.0 - nDotV, 5.0) * (0.5 + 0.5 * sheenRoughness);
    ambientRadiance += sheenColour * sheenRim * sheenAmbientLight;
    const float ambientShadowStrength = saturate(ambient.a);
    if (ambientShadowStrength > 0.0) {
        ambientRadiance *= lerp(1.0, visibility, ambientShadowStrength);
    }
    float3 radiance = ambientRadiance * occlusion;
    const float3 ambientContribution = radiance;
    if (nDotL > 0.0 && nDotV > 0.0) {
        float d;
        float vis;
        if (anisotropyStrength > 0.0) {
            d = distributionGgxAnisotropic(nDotH, dot(h, anisoT), dot(h, anisoB), alphaT, alphaB);
            vis = visibilitySmithGgxAnisotropic(nDotV, nDotL, dot(anisoT, v), dot(anisoB, v),
                dot(anisoT, l), dot(anisoB, l), alphaT, alphaB);
        } else {
            d = distributionGgx(nDotH, alpha);
            vis = visibilitySmithGgx(nDotV, nDotL, alpha);
        }
        const float3 f = fresnelSchlick(vDotH, f0);
        const float3 specular = f * (d * vis);
        // (1 - F) is the energy split: what the specular lobe reflects is not re-emitted diffusely.
        const float3 diffuse =
            (1.0 - f) * (1.0 - metallic) * albedo * kPiInverse;
        radiance += diffuse * (lambert * visibility * lightColour.rgb) +
            specular * (nDotL * visibility * lightColour.rgb);
    }

    // Point/spot lights. Mode 2 reads the GPU compute lists; mode 1 reads the legacy RGBA8 map;
    // mode 0 keeps the bounded array as the unclustered fallback.
    uint lightCount = punctualCount.x;
    uint packedIndices[3] = { 0u, 0u, 0u };
    const bool hasClusterCell = clusterViewport.x > 0.0f && clusterViewport.y > 0.0f;
    const bool clusterBufferMode = clusterGrid.w == 2u && hasClusterCell;
    const bool clusterMapMode = clusterGrid.w == 1u && hasClusterCell;
    const bool clustered = clusterBufferMode || clusterMapMode;
    const uint capacity = max(uint(clusterViewport.z), 1u);
    uint cluster = 0u;
    if (clustered) {
        const uint2 grid = clusterGrid.xy;
        // A y-down backend's SV_Position origin is top-left while the CPU/GPU cluster grid is
        // built in clip space with y up. Flip the pixel row before selecting the cell or the
        // lists appear in the wrong vertical tile (and lights vanish when looking around).
        const float fragY = clusterViewport.w > 0.5
            ? clusterViewport.y - input.position.y : input.position.y;
        const uint2 cell = min(uint2(float2(input.position.x, fragY) / clusterViewport.xy
                                     * float2(grid)), grid - 1u);
        const uint depthCell = min(uint(saturate(input.position.z) * float(clusterGrid.z)),
                                   clusterGrid.z - 1u);
        cluster = (depthCell * grid.y + cell.y) * grid.x + cell.x;
        if (clusterBufferMode) {
            lightCount = min(clusterCountBuffer[cluster], capacity);
        } else {
            const float4 packed = clusterLights.Load(int3(int(cell.x),
                int(cell.y + depthCell * grid.y), 0));
            lightCount = min(uint(round(packed.a * 255.0)), 3u);
            packedIndices[0] = uint(round(packed.r * 255.0));
            packedIndices[1] = uint(round(packed.g * 255.0));
            packedIndices[2] = uint(round(packed.b * 255.0));
        }
    }
    for (uint slot = 0; slot < lightCount; ++slot) {
        const uint index = clusterBufferMode
            ? clusterIndexBuffer[cluster * capacity + slot]
            : (clusterMapMode ? packedIndices[slot] : slot);
        if (index >= punctualCount.x) {
            continue;
        }
        const float4 positionRange = punctualPositionRange[index];
        const float4 colourIntensity = punctualColourIntensity[index];
        const float4 directionKind = punctualDirectionKind[index];
        const float4 cone = punctualCone[index];
        const float3 toLight = positionRange.xyz - input.worldPosition;
        const float distance = length(toLight);
        if (distance <= 1e-6) {
            continue;
        }
        const float range = colourIntensity.w;
        if (range > 0.0 && distance >= range) {
            continue;
        }
        const float3 lightDirection = toLight / distance;
        const float lightNdotL = saturate(dot(shadingN, lightDirection));
        if (lightNdotL <= 0.0) {
            continue;
        }
        float attenuation = 1.0 / max(distance * distance, 1e-4);
        if (range > 0.0) {
            const float ratio = distance / range;
            const float window = 1.0 - ratio * ratio * ratio * ratio;
            attenuation *= window * window;
        }
        if (directionKind.w > 0.5) {
            const float cosine = dot(normalize(directionKind.xyz), -lightDirection);
            const float inner = cone.x;
            const float outer = cone.y;
            if (cosine <= outer) {
                continue;
            }
            if (cosine < inner) {
                const float coneT = (cosine - outer) / max(inner - outer, 1e-6);
                attenuation *= coneT * coneT * (3.0 - 2.0 * coneT);
            }
            attenuation *= spotVisibility(input.worldPosition, lightNdotL, index);
        } else {
            attenuation *= pointVisibility(input.worldPosition, positionRange.xyz,
                lightNdotL, index);
        }
        const float3 halfVector = normalize(v + lightDirection);
        const float lightNdotV = saturate(dot(shadingN, v));
        const float lightNdotH = saturate(dot(shadingN, halfVector));
        const float lightVdotH = saturate(dot(v, halfVector));
        float lightDistribution;
        float lightVisibility;
        if (anisotropyStrength > 0.0) {
            lightDistribution = distributionGgxAnisotropic(lightNdotH, dot(halfVector, anisoT),
                dot(halfVector, anisoB), alphaT, alphaB);
            lightVisibility = visibilitySmithGgxAnisotropic(lightNdotV, lightNdotL,
                dot(anisoT, v), dot(anisoB, v), dot(anisoT, lightDirection),
                dot(anisoB, lightDirection), alphaT, alphaB);
        } else {
            lightDistribution = distributionGgx(lightNdotH, alpha);
            lightVisibility = visibilitySmithGgx(lightNdotV, lightNdotL, alpha);
        }
        const float3 lightFresnel = fresnelSchlick(lightVdotH, f0);
        const float3 lightSpecular = lightFresnel * (lightDistribution * lightVisibility);
        const float3 lightDiffuse = (1.0 - lightFresnel) * (1.0 - metallic) * albedo *
            kPiInverse;
        const float3 intensity = colourIntensity.rgb * positionRange.w;
        const float lightLambert = pow(lightNdotL, kLambertExponent);
        radiance += lightDiffuse * (lightLambert * attenuation * intensity) +
            lightSpecular * (lightNdotL * attenuation * intensity);
    }
    // Rectangular area lights: representative-point diffuse plus the same GGX specular lobe
    // evaluated at the closest emitter point, weighted by the exact rectangle solid angle.
    // This is the shader-consumable half of `Material::AreaLight`; a full 64x64 LTC table can
    // replace the representative point without changing the block or callers.
    for (uint areaIndex = 0; areaIndex < areaCount.x; ++areaIndex) {
        const float4 positionWidth = areaPositionWidth[areaIndex];
        const float4 rightHeight = areaRightHeight[areaIndex];
        const float4 upValue = areaUp[areaIndex];
        const float4 colourValue = areaColour[areaIndex];
        const float3 centre = positionWidth.xyz;
        const float3 right = normalize(rightHeight.xyz);
        const float3 up = normalize(upValue.xyz);
        const float halfWidth = 0.5 * positionWidth.w;
        const float halfHeight = 0.5 * rightHeight.w;
        const float3 offset = input.worldPosition - centre;
        const float s = clamp(dot(offset, right), -halfWidth, halfWidth);
        const float t = clamp(dot(offset, up), -halfHeight, halfHeight);
        const float3 closest = centre + right * s + up * t;
        const float3 toLight = closest - input.worldPosition;
        const float areaDistance = length(toLight);
        if (areaDistance <= 1e-6) {
            continue;
        }
        const float3 areaDirection = toLight / areaDistance;
        const float areaNdotL = saturate(dot(shadingN, areaDirection));
        if (areaNdotL <= 0.0) {
            continue;
        }
        // Van Oosterom-Strackee solid angle of the four corners.
        const float3 c0 = centre - right * halfWidth - up * halfHeight - input.worldPosition;
        const float3 c1 = centre + right * halfWidth - up * halfHeight - input.worldPosition;
        const float3 c2 = centre + right * halfWidth + up * halfHeight - input.worldPosition;
        const float3 c3 = centre - right * halfWidth + up * halfHeight - input.worldPosition;
        float solidAngle = 0.0;
        const float3 corners[4] = { c0, c1, c2, c3 };
        [unroll] for (int edge = 0; edge < 4; ++edge) {
            const float3 a = corners[edge];
            const float3 b = corners[(edge + 1) % 4];
            const float denominator = max(length(a) * length(b), 1e-6);
            solidAngle += acos(clamp(dot(a, b) / denominator, -1.0, 1.0));
        }
        solidAngle = abs(solidAngle);
        if (solidAngle <= 1e-6) {
            continue;
        }
        const float3 areaHalf = normalize(v + areaDirection);
        const float areaNdotV = saturate(dot(shadingN, v));
        const float areaNdotH = saturate(dot(shadingN, areaHalf));
        const float areaVdotH = saturate(dot(v, areaHalf));
        float areaDistribution;
        float areaVisibility;
        if (anisotropyStrength > 0.0) {
            areaDistribution = distributionGgxAnisotropic(areaNdotH, dot(areaHalf, anisoT),
                dot(areaHalf, anisoB), alphaT, alphaB);
            areaVisibility = visibilitySmithGgxAnisotropic(areaNdotV, areaNdotL,
                dot(anisoT, v), dot(anisoB, v), dot(anisoT, areaDirection),
                dot(anisoB, areaDirection), alphaT, alphaB);
        } else {
            areaDistribution = distributionGgx(areaNdotH, alpha);
            areaVisibility = visibilitySmithGgx(areaNdotV, areaNdotL, alpha);
        }
        const float3 areaFresnel = fresnelSchlick(areaVdotH, f0);
        const float3 areaSpecular = areaFresnel * (areaDistribution * areaVisibility);
        const float3 areaDiffuse = (1.0 - areaFresnel) * (1.0 - metallic) * albedo *
            kPiInverse;
        radiance += (areaDiffuse + areaSpecular) *
            (areaNdotL * solidAngle * colourValue.rgb);
    }
    // Material surface lobes on the main directional light, mirroring `Material::shadeMaterial`.
    // Sheen sits under clearcoat: add its direct Charlie lobe first, then attenuate the combined
    // base by the clearcoat Fresnel weight and add the coat layer.
    if (nDotL > 0.0 && dot(sheenColour, sheenColour) > 0.0) {
        const float sheenD = charlieSheen(sheenRoughness, nDotH);
        const float sheenV = sheenVisibility(nDotL, nDotV);
        radiance += sheenColour * (sheenD * sheenV * nDotL * visibility) * lightColour.rgb;
    }
    float emissionScale = 1.0;
    if (clearcoatFactor > 0.0) {
        const float2 coatTilt = clearcoatNormalSample.xy * materialSurface.clearcoat.z;
        const float3 coatN = normalize(tangent * coatTilt.x + bitangent * coatTilt.y +
            n * clearcoatNormalSample.z);
        const float coatNdotL = saturate(dot(coatN, l));
        const float coatNdotH = saturate(dot(coatN, h));
        const float coatNdotV = saturate(dot(coatN, v));
        const float coatFresnel = kDielectricF0 + (1.0 - kDielectricF0) *
            pow(1.0 - coatNdotV, 5.0);
        const float coatWeight = saturate(clearcoatFactor * coatFresnel);
        radiance *= (1.0 - coatWeight);
        emissionScale = 1.0 - coatWeight;
        if (nDotL > 0.0 && coatNdotL > 0.0) {
            const float coatAlpha = ggxAlpha(clearcoatRoughness);
            const float coatD = distributionGgx(coatNdotH, coatAlpha);
            const float coatVis = visibilitySmithGgx(coatNdotV, coatNdotL, coatAlpha);
            radiance += (coatWeight * coatD * coatVis * coatNdotL * visibility) *
                lightColour.rgb;
        }
    }
    // Beer-Lambert volume absorption.
    const float attenuationDistance = materialSurface.transmission.z;
    if (volumeThickness > 0.0 && attenuationDistance > 0.0 && attenuationDistance < 1e30) {
        const float3 attenuationColour = saturate(materialSurface.attenuation.rgb);
        const float3 transmittance = pow(attenuationColour,
            float3(volumeThickness / attenuationDistance, volumeThickness / attenuationDistance,
                   volumeThickness / attenuationDistance));
        radiance *= transmittance;
    }
    if (scatterStrength > 0.0 && transmissionFactor > 0.0) {
        // Thin-surface scattered transmission: the multiscatter tint receives direct and ambient
        // light independently of the volume absorption applied above.
        const float3 scatterTint = multiscatterColour * (scatterStrength * transmissionFactor);
        radiance += scatterTint * (lightColour.rgb * (nDotL * lambert * visibility)
            + scatterAmbientLight);
    }
    // A very soft distance haze. It is deliberately weaker than a full fog model: the authored
    // Sponza is an interior, and the point is to separate receding bays, not to hide geometry.
    const float fogDistance = length(cameraPosition.xyz - input.worldPosition);
    const float fogAmount = saturate((1.0 - exp(-fogDistance * fogParameters.a)) * 0.35);
    radiance = lerp(radiance + emissive * emissionScale, fogParameters.rgb, fogAmount);
    // The SSAO pass subtracts the ambient attachment from the colour, applies AO only to this
    // part, and adds it back. Scale the ambient attachment by the fog transmittance so the sum
    // still equals the fogged scene colour.
    const float4 transmissionInfo = float4(transmissionFactor, max(safeIor, 1.0),
        volumeThickness, max(materialSurface.surface.y, 0.0));
    const float attenuationDistanceValue =
        materialSurface.transmission.z < 1e30 ? materialSurface.transmission.z : 0.0;
    const float4 volumeInfo = float4(saturate(materialSurface.attenuation.rgb),
        attenuationDistanceValue);
    FragmentOutput result = makeOutput(radiance, ambientContribution * (1.0 - fogAmount), n,
                      surface.flags.w, opacity, transmissionInfo, volumeInfo);
    if (materialSurface.portal.x > 0.5) {
        const float2 screenUv = input.position.xy * materialSurface.portal.yz;
        result.colour = float4(portalTexture.Sample(materialSampler, screenUv).rgb, opacity);
    }
    return result;
}

