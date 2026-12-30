// Lean Core-PBR variant of `lambert.frag.hlsl` for standard glTF metallic-roughness materials.
//
// Shares the exact binding slots, `VsOutput` and 5-MRT `FragmentOutput` layout of `lambert.frag`
// so it plugs directly into `ForwardPass::Layout`, while stripping inactive extensions (clearcoat,
// sheen, iridescence, anisotropy, transmission, refraction, volume absorption, scatter, detail,
// macro, portal, probes, radiance cascades, PCSS/VSM, parallax, hashed-alpha, SSD).
// `Gfx::isCorePbrEligible` guarantees a draw only reaches this module when those features are off.
//
// Linearity: inputs and outputs are linear radiance; tonemapping and sRGB encoding happen once in
// `Gfx::ColorGradingPass` (or here when `surface.flags.w == 0`).

#include "pbr_shading.hlsl"
#include "luminance.hlsl"
#include "ibl_common.hlsl"
#include "ltc_quad.hlsl"
#include "frame_constants.hlsl"

// Punctual and area lights (`Gfx::PunctualLightBlock`).
[[vk::binding(2, 2)]] cbuffer LightConstants : register(b2) {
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
    uint4 clusterGrid;                  // x/y/z grid, w mode (0 = array, 1 = map, 2 = buffer)
    float4 clusterViewport;             // x/y pixel extent, z capacity, w y-down flip
    float4 clusterSliceDepth;           // x near plane, y far plane, z logarithmic flag
};

// Shadows (single-texture atlas PCF-only subset of `shadow_visibility.hlsl`).
[[vk::binding(0, 0)]] Texture2D<float> shadowMap : register(t0);
[[vk::binding(9, 0)]] Texture2D<float> spotShadowMap : register(t11);
[[vk::binding(11, 0)]] Texture2D<float> pointShadowAtlas : register(t13);
[[vk::binding(0, 1)]] SamplerState shadowSampler : register(s0);

// Environment / IBL.
[[vk::binding(10, 0)]] TextureCube<float4> environmentCube : register(t12);
[[vk::binding(12, 0)]] Texture2DArray<float4> irradianceCube : register(t10);
[[vk::binding(13, 0)]] Texture2DArray<float4> prefilteredCube : register(t11);
[[vk::binding(14, 0)]] Texture2D<float4> brdfLutTexture : register(t13);
[[vk::binding(6, 1)]] SamplerState environmentSampler : register(s6);

// Core five PBR material textures and samplers.
[[vk::binding(1, 0)]] Texture2D<float4> baseColourTexture : register(t1);
[[vk::binding(2, 0)]] Texture2D<float4> metallicRoughnessTexture : register(t2);
[[vk::binding(3, 0)]] Texture2D<float4> normalTexture : register(t3);
[[vk::binding(4, 0)]] Texture2D<float4> occlusionTexture : register(t4);
[[vk::binding(5, 0)]] Texture2D<float4> emissiveTexture : register(t5);
[[vk::binding(1, 1)]] SamplerState baseColourSampler : register(s1);
[[vk::binding(2, 1)]] SamplerState metallicRoughnessSampler : register(s2);
[[vk::binding(3, 1)]] SamplerState normalSampler : register(s3);
[[vk::binding(4, 1)]] SamplerState occlusionSampler : register(s4);
[[vk::binding(5, 1)]] SamplerState emissiveSampler : register(s5);

// Clustered light map / GPU lists.
[[vk::binding(6, 0)]] Texture2D<float4> clusterLights : register(t6);
[[vk::binding(2, 3)]] StructuredBuffer<uint> clusterCountBuffer : register(t7);
[[vk::binding(4, 3)]] StructuredBuffer<uint> clusterIndexBuffer : register(t8);

struct MaterialSurfaceConstants {
    float4 clearcoat;
    float4 sheen;
    float4 transmission;
    float4 attenuation;
    float4 iridescence;
    float4 anisotropy;
    float4 specular;
    float4 surface;
    float4 scatter;
    uint4 features;
    float4 detail;
    float4 macro;
    float4 portal;
    float4 parallax;
    float4 curvature;
    float4 uvRow0[20];
    float4 uvRow1[20];
};
[[vk::binding(3, 2)]] cbuffer MaterialSurface : register(b3) { MaterialSurfaceConstants materialSurface; };

struct SurfaceConstants {
    float4 baseColour;
    uint4 flags;
    float4 surfaceParameters;
    float4 emissive;
};
[[vk::binding(1, 2)]] cbuffer Surface : register(b1) { SurfaceConstants surface; };

struct VsOutput {
    float4 position : SV_Position;
    float3 normal : TEXCOORD0;
    float4 colour : TEXCOORD1;
    float3 worldPosition : TEXCOORD2;
    float2 uv : TEXCOORD3;
    float4 tangent : TEXCOORD4;
    float2 uv1 : TEXCOORD5;
    float3 objectPosition : TEXCOORD6;
};

struct FragmentOutput {
    float4 colour : SV_Target0;
    float4 normal : SV_Target1;
    float4 ambient : SV_Target2;
    float4 surfaceData : SV_Target3;
    float4 volumeData : SV_Target4;
};

static const uint kSpotShadowSlots = 4u;
static const uint kPointShadowSlots = 4u;
static const uint kSpotAtlasColumns = 2u;
static const uint kSpotAtlasRows = 2u;
static const uint kPointAtlasColumns = 6u;
static const uint kPointAtlasRows = 4u;

float clusterSliceCoordinate(uint4 grid, float4 sliceDepth, float unitDepth) {
    if (sliceDepth.z > 0.5 && sliceDepth.x > 0.0 && sliceDepth.y > sliceDepth.x) {
        const float nearPlane = sliceDepth.x;
        const float farPlane = sliceDepth.y;
        const float logRatio = log(farPlane / nearPlane);
        if (logRatio > 1e-6) {
            const float denominator = max(farPlane - unitDepth * (farPlane - nearPlane), 1e-6);
            const float viewDepth = nearPlane * farPlane / denominator;
            return float(grid.z) * log(max(viewDepth / nearPlane, 1e-6)) / logRatio;
        }
    }
    return unitDepth * float(grid.z);
}

void cascadeAtlasTransform(uint cascade, out float2 tileOffset, out float2 tileScale) {
    if (shadowAtlas.x < 0.5 || shadowAtlas.y < 0.5) {
        tileOffset = float2(0.0, 0.0);
        tileScale = float2(1.0, 1.0);
        return;
    }
    const uint columns = max(uint(shadowAtlas.x + 0.5), 1u);
    const uint rows = max(uint(shadowAtlas.y + 0.5), 1u);
    const uint column = cascade % columns;
    const uint row = cascade / columns;
    tileScale = 1.0 / float2(float(columns), float(rows));
    tileOffset = float2(float(column), float(rows - 1u - row)) * tileScale;
}

float cascadeVisibilityPcf(float3 world, float nDotL, uint cascade, float2 screenPosition) {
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
    const float receiverDepth = ndc.z;
    if (any(uv < float2(0.0, 0.0)) || any(uv > float2(1.0, 1.0)) || receiverDepth < 0.0 ||
        receiverDepth > 1.0) {
        return 1.0;
    }
    const float bias = max(shadowParameters.z, 0.0) +
                       max(shadowParameters.w, 0.0) * (1.0 - saturate(nDotL));
    const float compare = receiverDepth - bias;
    const float texel = shadowParameters.y;
    float2 tileOffset;
    float2 tileScale;
    cascadeAtlasTransform(cascade, tileOffset, tileScale);
    const int grid = max(int(shadowQuality.x + 0.5), 2);
    if (grid > 2) {
        const int halfGrid = (grid - 1) / 2;
        const float noise = frac(52.9829189 * frac(
            dot(screenPosition, float2(0.06711056, 0.00583715))));
        const float angle = noise * 6.2831853;
        const float sine = sin(angle);
        const float cosine = cos(angle);
        const float2 stepX = float2(cosine, sine) * texel;
        const float2 stepY = float2(-sine, cosine) * texel;
        float lit = 0.0;
        [loop] for (int y = -halfGrid; y <= halfGrid; ++y) {
            const float2 rowUv = uv + float(y) * stepY;
            [loop] for (int x = -halfGrid; x <= halfGrid; ++x) {
                const float2 sampleUv = clamp(rowUv + float(x) * stepX,
                                              float2(0.0, 0.0), float2(1.0, 1.0));
                const float stored = shadowMap.SampleLevel(
                    shadowSampler, tileOffset + sampleUv * tileScale, 0);
                lit += compare <= stored ? 1.0 : 0.0;
            }
        }
        return lit / float(grid * grid);
    }
    const float2 texelMax = float2(1.0, 1.0) / texel - 1.0;
    const float2 texelPosition = clamp(uv / texel - 0.5, float2(0.0, 0.0), texelMax);
    const float2 base = floor(texelPosition);
    const float2 blend = texelPosition - base;
    float lit = 0.0;
    [unroll] for (int y = 0; y < 2; ++y) {
        [unroll] for (int x = 0; x < 2; ++x) {
            const float2 sampleUv = (base + float2(x, y) + 0.5) * texel;
            const float stored = shadowMap.SampleLevel(
                shadowSampler, tileOffset + sampleUv * tileScale, 0);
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

float shadowVisibilityPcf(float3 world, float nDotL, float2 screenPosition) {
    if (shadowParameters.x < 0.5) {
        return 1.0;
    }
    const uint cascadeCount = shadowCascadeSplits.z < 1.5 ? 1u
        : (shadowCascadeSplits.z < 2.5 ? 2u : 3u);
    uint primary = 0u;
    uint secondary = 0u;
    float blend = 0.0;
    if (cascadeCount > 1u) {
        const float distance = length(world - cameraPosition.xyz);
        const float split0 = shadowCascadeSplits.x;
        const float split1 = shadowCascadeSplits.y;
        if (distance < split0) {
            primary = 0u;
        } else if (cascadeCount > 2u && distance < split1) {
            primary = 1u;
        } else {
            primary = cascadeCount > 2u ? 2u : 1u;
        }
        secondary = primary;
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
    }
    float primaryVisibility = 1.0;
    float secondaryVisibility = 1.0;
    const uint passes = blend > 0.0 ? 2u : 1u;
    [loop] for (uint pass = 0u; pass < passes; ++pass) {
        const uint cascade = (pass == 0u) ? primary : secondary;
        const float vis = cascadeVisibilityPcf(world, nDotL, cascade, screenPosition);
        if (pass == 0u) {
            primaryVisibility = vis;
        } else {
            secondaryVisibility = vis;
        }
    }
    return blend > 0.0 ? lerp(primaryVisibility, secondaryVisibility, blend) : primaryVisibility;
}

float spotVisibility(float3 world, float nDotL, uint lightIndex) {
    [loop] for (uint slot = 0u; slot < kSpotShadowSlots; ++slot) {
        const float4 parameters = spotShadowArrayParameters[slot];
        if (parameters.x < 0.5 || uint(parameters.w + 0.5) != lightIndex) {
            continue;
        }
        const float4 clip = mul(spotShadowViewProjections[slot], float4(world, 1.0));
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
        const float bias = max(parameters.z, 0.0) +
            max(shadowParameters.w, 0.0) * (1.0 - saturate(nDotL));
        const float compare = receiverDepth - bias;
        const float texel = parameters.y;
        const float2 texelMax = float2(1.0, 1.0) / texel - 1.0;
        const float2 texelPosition = clamp(uv / texel - 0.5, float2(0.0, 0.0), texelMax);
        const float2 base = floor(texelPosition);
        const float2 blend = texelPosition - base;
        const float2 tile = float2(float(slot % kSpotAtlasColumns),
                                   float(kSpotAtlasRows - 1u - slot / kSpotAtlasColumns));
        const float2 invAtlas = 1.0 / float2(kSpotAtlasColumns, kSpotAtlasRows);
        const float2 tileOffset = tile * invAtlas;
        float lit = 0.0;
        [unroll] for (int y = 0; y < 2; ++y) {
            [unroll] for (int x = 0; x < 2; ++x) {
                const float2 sampleUv = (base + float2(x, y) + 0.5) * texel;
                const float2 atlasUv = tileOffset + sampleUv * invAtlas;
                const float stored = spotShadowMap.SampleLevel(shadowSampler, atlasUv, 0);
                const float wx = x == 0 ? 1.0 - blend.x : blend.x;
                const float wy = y == 0 ? 1.0 - blend.y : blend.y;
                lit += wx * wy * (compare <= stored ? 1.0 : 0.0);
            }
        }
        return lit;
    }
    return 1.0;
}

float pointVisibility(float3 world, float3 lightPosition, float nDotL, uint lightIndex) {
    [loop] for (uint slot = 0u; slot < kPointShadowSlots; ++slot) {
        const float4 parameters = pointShadowArrayParameters[slot];
        if (parameters.x < 0.5 || uint(parameters.w + 0.5) != lightIndex) {
            continue;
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
        const float4 clip = mul(pointShadowViewProjections[slot * 6u + face], float4(world, 1.0));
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
        const float bias = max(parameters.z, 0.0) +
            max(shadowParameters.w, 0.0) * (1.0 - saturate(nDotL));
        const float compare = receiverDepth - bias;
        const float texel = parameters.y;
        const float2 texelMax = float2(1.0, 1.0) / texel - 1.0;
        const float2 texelPosition = clamp(uv / texel - 0.5, float2(0.0, 0.0), texelMax);
        const float2 base = floor(texelPosition);
        const float2 blend = texelPosition - base;
        const uint column = (slot % 2u) * 3u + (face % 3u);
        const uint row = (slot / 2u) * 2u + (face / 3u);
        const float2 tile = float2(float(column), float(kPointAtlasRows - 1u - row));
        const float2 invAtlas = 1.0 / float2(kPointAtlasColumns, kPointAtlasRows);
        const float2 tileOffset = tile * invAtlas;
        float lit = 0.0;
        [unroll] for (int y = 0; y < 2; ++y) {
            [unroll] for (int x = 0; x < 2; ++x) {
                const float2 sampleUv = (base + float2(x, y) + 0.5) * texel;
                const float2 atlasUv = tileOffset + sampleUv * invAtlas;
                const float stored = pointShadowAtlas.SampleLevel(shadowSampler, atlasUv, 0);
                const float wx = x == 0 ? 1.0 - blend.x : blend.x;
                const float wy = y == 0 ? 1.0 - blend.y : blend.y;
                lit += wx * wy * (compare <= stored ? 1.0 : 0.0);
            }
        }
        return lit;
    }
    return 1.0;
}

float3 environmentSample(float3 direction, float mip) {
    if (environmentParameters.x > 1.5) {
        uint face = 0u;
        const float2 uv = iblCubeFaceUv(direction, face);
        return prefilteredCube.SampleLevel(environmentSampler,
            float3(uv, float(face)), mip).rgb;
    }
    return environmentCube.SampleLevel(environmentSampler, direction, mip).rgb;
}

void buildTangentFrame(float3 n, float4 tangentInput, float3 worldPosition, float2 uv,
                       out float3 tangent, out float3 bitangent) {
    float tangentSign = tangentInput.w >= 0.0 ? 1.0 : -1.0;
    tangent = tangentInput.xyz;
    tangent = tangent - n * dot(n, tangent);
    if (dot(tangent, tangent) < 1e-8) {
        const float3 dp1 = ddx(worldPosition);
        const float3 dp2 = ddy(worldPosition);
        const float2 duv1 = ddx(uv);
        const float2 duv2 = ddy(uv);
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
            const float3 helper = abs(n.y) < 0.999 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
            tangent = normalize(cross(helper, n));
            tangentSign = 1.0;
        }
    }
    tangent = normalize(tangent);
    bitangent = cross(n, tangent) * tangentSign;
}

float3 outputColour(float3 linearRadiance, uint hdr) {
    if (hdr != 0u) {
        return linearRadiance;
    }
    return pow(saturate(linearRadiance), 1.0 / 2.2);
}

FragmentOutput makeOutput(float3 linearRadiance, float3 ambientRadiance, float3 normal,
                          uint hdr, float opacity, float ior, float roughness, float ambientShare) {
    FragmentOutput output;
    output.colour = float4(outputColour(linearRadiance, hdr), opacity);
    output.normal = float4(normalize(normal) * 0.5 + 0.5, roughness);
    output.ambient = float4(ambientRadiance, ambientShare);
    output.surfaceData = float4(0.0, max(ior, 1.0), 0.0, 0.0);
    output.volumeData = float4(1.0, 1.0, 1.0, 0.0);
    return output;
}

float2 uvForFast(uint slot, float2 uv0, float2 uv1, bool hasUvTransform) {
    if (!hasUvTransform) {
        return uv0;
    }
    const float4 row0 = materialSurface.uvRow0[slot];
    const float4 row1 = materialSurface.uvRow1[slot];
    const float2 uv = row0.w > 0.5 ? uv1 : uv0;
    return float2(row0.x * uv.x + row0.y * uv.y + row0.z,
                  row1.x * uv.x + row1.y * uv.y + row1.z);
}

#if defined(LOTTE_LAMBERT_OPAQUE_EARLYZ)
[earlydepthstencil]
#endif
FragmentOutput main(VsOutput input) {
    const uint shaderFlagBits = uint(max(materialSurface.surface.z, 0.0) + 0.5);
    const bool flagsPopulated = (shaderFlagBits & 1024u) != 0u;
    const bool hasUvTransform = !flagsPopulated || (shaderFlagBits & 256u) != 0u;
    const bool hasNormalMapFlag = !flagsPopulated || (shaderFlagBits & 8u) != 0u;
    const float3 n = normalize(input.normal);
    const float2 surfaceUv = input.uv;

    const float4 baseSample = baseColourTexture.Sample(baseColourSampler,
        uvForFast(0u, surfaceUv, input.uv1, hasUvTransform));
    const float3 albedo = saturate(surface.baseColour.rgb * srgbToLinear(baseSample.rgb) * input.colour.rgb);
    const float opacity = saturate(surface.baseColour.a * baseSample.a * input.colour.a);
    float outputAlpha = opacity;
#if !defined(LOTTE_LAMBERT_OPAQUE_EARLYZ)
    if (surface.flags.y != 0) {
        const float cutoff = saturate(surface.surfaceParameters.w);
        outputAlpha = saturate((opacity - cutoff) / max(1.0 - cutoff, 1e-5));
        if (opacity < surface.surfaceParameters.w) {
            discard;
        }
    }
#endif
    float metallic = saturate(surface.surfaceParameters.x);
    float roughness = saturate(surface.surfaceParameters.y);
    if (!flagsPopulated || (shaderFlagBits & 128u) != 0u) {
        const float4 metallicRoughness = metallicRoughnessTexture.Sample(metallicRoughnessSampler,
            uvForFast(1u, surfaceUv, input.uv1, hasUvTransform));
        metallic = saturate(surface.surfaceParameters.x * metallicRoughness.b);
        roughness = saturate(surface.surfaceParameters.y * metallicRoughness.g);
    }
    const float normalScale = surface.surfaceParameters.z;
    float occlusion = 1.0;
    if (surface.flags.z != 0u) {
        occlusion = occlusionTexture.Sample(occlusionSampler,
            uvForFast(3u, surfaceUv, input.uv1, hasUvTransform)).r;
    }
    float3 emissive = float3(0.0, 0.0, 0.0);
    if (surface.emissive.a > 0.0 && any(surface.emissive.rgb > 0.0)) {
        emissive = surface.emissive.rgb * (surface.emissive.a * 100.0) *
            srgbToLinear(emissiveTexture.Sample(emissiveSampler,
                uvForFast(4u, surfaceUv, input.uv1, hasUvTransform)).rgb);
    }

    const float safeIor = max(materialSurface.surface.x, 1.0);
    if (surface.flags.x != 0) {
        return makeOutput(albedo + emissive, float3(0.0, 0.0, 0.0), n,
                          surface.flags.w, outputAlpha, safeIor,
                          saturate(surface.surfaceParameters.y), 0.0);
    }

    float3 shadingN = n;
    if (hasNormalMapFlag) {
        float3 tangent;
        float3 bitangent;
        buildTangentFrame(n, input.tangent, input.worldPosition, surfaceUv, tangent, bitangent);
        const float3 sampledNormalRaw = normalTexture.Sample(normalSampler,
            uvForFast(2u, surfaceUv, input.uv1, hasUvTransform)).xyz * 2.0 - 1.0;
        const float3 sampledNormal = dot(sampledNormalRaw, sampledNormalRaw) < 1e-8
            ? float3(0.0, 0.0, 1.0) : sampledNormalRaw;
        const float2 tilt = sampledNormal.xy * normalScale;
        shadingN = normalize(tangent * tilt.x + bitangent * tilt.y + n * sampledNormal.z);
    }

    const float3 l = normalize(lightDirection.xyz);
    const float3 v = normalize(cameraPosition.xyz - input.worldPosition);
    const float3 h = normalize(v + l);

    const float nDotL = saturate(dot(shadingN, l));
    const float nDotV = saturate(dot(shadingN, v));
    const float nDotH = saturate(dot(shadingN, h));
    const float vDotH = saturate(dot(v, h));
    const float alpha = ggxAlpha(roughness);
    const float iorRatio = (safeIor - 1.0) / (safeIor + 1.0);
    const float baseDielectricF0 = iorRatio * iorRatio;
    const float specularFactor = saturate(materialSurface.specular.x);
    const float3 specularColour = float3(materialSurface.specular.y, materialSurface.specular.z,
                                         materialSurface.specular.w);
    const float3 specularDielectric = min(baseDielectricF0 * specularFactor, 1.0) * specularColour;
    const float3 f0 = lerp(specularDielectric, albedo, metallic);

    const float visibility = (nDotL > 0.0 || ambient.a > 0.0)
        ? shadowVisibilityPcf(input.worldPosition, nDotL, input.position.xy) : 1.0;
    const float lambert = pow(nDotL, kLambertExponent);

    float3 ambientRadiance;
    float ambientSpecularShare = 0.0;
    const bool prefilteredEnvironment = environmentParameters.x > 1.5;
    if (environmentParameters.x > 0.5) {
        uint irradianceFace = 0u;
        const float2 irradianceUv = iblCubeFaceUv(shadingN, irradianceFace);
        const float3 diffuseIrradiance = prefilteredEnvironment
            ? irradianceCube.SampleLevel(environmentSampler,
                float3(irradianceUv, float(irradianceFace)), 0).rgb
            : environmentCube.SampleLevel(environmentSampler, shadingN,
                environmentParameters.z).rgb;
        const float mip = roughness * environmentParameters.w;
        const float3 reflection = reflect(-v, shadingN);
        const float3 prefiltered = environmentSample(reflection, mip);
        const float2 brdf = prefilteredEnvironment
            ? brdfLutTexture.SampleLevel(environmentSampler, float2(roughness, nDotV), 0).xy
            : integrateBrdf(nDotV, roughness);
        const float3 specularIblScale = specularMultiscatterScale(f0, brdf);
        const float3 diffuseIbl = albedo * (1.0 - metallic) * diffuseIrradiance *
            environmentParameters.y;
        const float3 specularIbl = prefiltered * (f0 * brdf.x + brdf.y) * specularIblScale *
            environmentParameters.y * horizonFade(reflection, input.normal);
        ambientRadiance = diffuseIbl + specularIbl;
        const float diffuseLuminance = rec709Luminance(diffuseIbl);
        const float specularLuminance = rec709Luminance(specularIbl);
        ambientSpecularShare = specularLuminance /
            max(diffuseLuminance + specularLuminance, 1e-5);
    } else {
        const float3 constantAmbient = ambient.rgb * (0.75 + 0.35 * shadingN.y);
        ambientRadiance = albedo * (1.0 - metallic) * constantAmbient;
    }
    const float ambientShadowStrength = saturate(ambient.a);
    if (ambientShadowStrength > 0.0) {
        ambientRadiance *= lerp(1.0, visibility, ambientShadowStrength);
    }

    float3 radiance = ambientRadiance * multiBounceAO(occlusion, albedo);
    const float3 ambientContribution = radiance;
    const float3 directMultiscatter = specularMultiscatterScale(f0, integrateBrdf(nDotV, roughness));
    if (nDotL > 0.0 && nDotV > 0.0) {
        const float d = distributionGgx(nDotH, alpha);
        const float vis = visibilitySmithGgx(nDotV, nDotL, alpha);
        const float3 f = fresnelSchlick(vDotH, f0);
        const float3 specular = f * (d * vis) * directMultiscatter;
        const float3 diffuse = (1.0 - f) * (1.0 - metallic) * albedo * kPiInverse;
        radiance += diffuse * (lambert * visibility * lightColour.rgb) +
            specular * (nDotL * visibility * lightColour.rgb);
    }

    // Clustered punctual lights.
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
        const float fragY = clusterViewport.w > 0.5
            ? clusterViewport.y - input.position.y : input.position.y;
        const uint2 cell = min(uint2(float2(input.position.x, fragY) / clusterViewport.xy
                                     * float2(grid)), grid - 1u);
        const float sliceCoordinate = clusterSliceCoordinate(clusterGrid, clusterSliceDepth,
                                                             saturate(input.position.z));
        const uint depthCell = min(uint(sliceCoordinate), clusterGrid.z - 1u);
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
        const float distSq = dot(toLight, toLight);
        const float range = colourIntensity.w;
        if (distSq <= 1e-12 || (range > 0.0 && distSq >= range * range)) {
            continue;
        }
        const float invDistance = rsqrt(distSq);
        const float3 pLightDir = toLight * invDistance;
        const float lightNdotL = saturate(dot(shadingN, pLightDir));
        if (lightNdotL <= 0.0) {
            continue;
        }
        float attenuation = 1.0 / max(distSq, 1e-4);
        if (range > 0.0) {
            const float ratioSq = distSq / (range * range);
            const float window = 1.0 - ratioSq * ratioSq;
            attenuation *= window * window;
        }
        if (directionKind.w > 0.5) {
            const float cosine = dot(normalize(directionKind.xyz), -pLightDir);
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
        const float3 halfVector = normalize(v + pLightDir);
        const float lightNdotH = saturate(dot(shadingN, halfVector));
        const float lightVdotH = saturate(dot(v, halfVector));
        const float lightDistribution = distributionGgx(lightNdotH, alpha);
        const float lightVisibility = visibilitySmithGgx(nDotV, lightNdotL, alpha);
        const float3 lightFresnel = fresnelSchlick(lightVdotH, f0);
        const float3 lightSpecular = lightFresnel * (lightDistribution * lightVisibility)
            * directMultiscatter;
        const float3 lightDiffuse = (1.0 - lightFresnel) * (1.0 - metallic) * albedo * kPiInverse;
        const float3 intensity = colourIntensity.rgb * positionRange.w;
        const float lightLambert = pow(lightNdotL, kLambertExponent);
        radiance += lightDiffuse * (lightLambert * attenuation * intensity) +
            lightSpecular * (lightNdotL * attenuation * intensity);
    }

    // Rectangular area lights via LTC.
    [loop] for (uint areaIndex = 0; areaIndex < areaCount.x; ++areaIndex) {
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
        const float areaNdotL = saturate(dot(shadingN, toLight / areaDistance));
        const float3 corners[4] = {
            centre - right * halfWidth - up * halfHeight,
            centre + right * halfWidth - up * halfHeight,
            centre + right * halfWidth + up * halfHeight,
            centre - right * halfWidth + up * halfHeight,
        };
        bool frontSide = false;
        [unroll] for (int corner = 0; corner < 4; ++corner) {
            if (dot(shadingN, corners[corner] - input.worldPosition) >= 0.0) {
                frontSide = true;
            }
        }
        if (!frontSide) {
            continue;
        }
        float solidAngle = 0.0;
        [unroll] for (int edge = 0; edge < 4; ++edge) {
            const float3 a = corners[edge] - input.worldPosition;
            const float3 b = corners[(edge + 1) % 4] - input.worldPosition;
            const float denominator = max(length(a) * length(b), 1e-6);
            solidAngle += acos(clamp(dot(a, b) / denominator, -1.0, 1.0));
        }
        solidAngle = abs(solidAngle);
        if (solidAngle <= 1e-6) {
            continue;
        }
        const float areaNdotV = saturate(dot(shadingN, v));
        float4 ltcTransform;
        float2 ltcTerms;
        ltcLookup(roughness, areaNdotV, ltcTransform, ltcTerms);
        const float ltcIntegral = ltcEvaluateQuad(shadingN, v, input.worldPosition,
            ltcTransform, corners);
        const float3 ltcFresnel = f0 * ltcTerms.x + (1.0 - f0) * ltcTerms.y;
        const float3 areaSpecular = ltcFresnel * ltcIntegral;
        const float3 areaDiffuse = (1.0 - metallic) * albedo * kPiInverse;
        radiance += (areaDiffuse * (areaNdotL * solidAngle) + areaSpecular) * colourValue.rgb;
    }

    const float fogDistance = length(cameraPosition.xyz - input.worldPosition);
    const float fogAmount = saturate((1.0 - exp(-fogDistance * fogParameters.a)) * 0.35);
    radiance = lerp(radiance + emissive, fogParameters.rgb, fogAmount);
    return makeOutput(radiance, ambientContribution * (1.0 - fogAmount), n,
                      surface.flags.w, outputAlpha, safeIor, roughness, ambientSpecularShare);
}
