// Direct-light shadow visibility: the transcription of `DirectionalShadowMap::visibility` and its
// spot/point siblings, shared by the forward shader (`lambert.frag.hlsl`) and the water surface
// (`water.frag.hlsl`).
//
// Binding slots are the forward pass's: the three cascade maps at set 0 slots 0, 7 and 8, the spot
// atlas at 9, the multi-light point face atlas at 11 and the nearest/clamp shadow sampler at set 1
// slot 0. A pass that includes this header binds those slots (`ForwardPass`, `WaterPass`). Every
// lookup returns 1 ("not proven shadowed") when its `*ShadowParameters.x` flag is 0, so a 1x1
// fallback keeps the pipeline complete without a map.
#ifndef LOTTE_SHADOW_VISIBILITY_HLSL
#define LOTTE_SHADOW_VISIBILITY_HLSL

#include "frame_constants.hlsl"

[[vk::binding(0, 0)]] Texture2D<float> shadowMap : register(t0);
[[vk::binding(7, 0)]] Texture2D<float> shadowMap1 : register(t9);
[[vk::binding(8, 0)]] Texture2D<float> shadowMap2 : register(t10);
[[vk::binding(9, 0)]] Texture2D<float> spotShadowMap : register(t11);
[[vk::binding(11, 0)]] Texture2D<float> pointShadowAtlas : register(t13);
[[vk::binding(0, 1)]] SamplerState shadowSampler : register(s0);

static const uint kSpotShadowSlots = 4u;
static const uint kPointShadowSlots = 4u;
static const uint kSpotAtlasColumns = 2u;
static const uint kSpotAtlasRows = 2u;
static const uint kPointAtlasColumns = 6u;
static const uint kPointAtlasRows = 4u;

void cascadeAtlasTransform(uint cascade, out bool useAtlas, out float2 tileOffset,
                           out float2 tileScale) {
    if (shadowAtlas.x < 0.5 || shadowAtlas.y < 0.5) {
        useAtlas = false;
        tileOffset = float2(0.0, 0.0);
        tileScale = float2(1.0, 1.0);
        return;
    }
    useAtlas = true;
    const uint columns = max(uint(shadowAtlas.x + 0.5), 1u);
    const uint rows = max(uint(shadowAtlas.y + 0.5), 1u);
    const uint column = cascade % columns;
    const uint row = cascade / columns;
    tileScale = 1.0 / float2(float(columns), float(rows));
    tileOffset = float2(float(column), float(rows - 1u - row)) * tileScale;
}

float2 cascadeAtlasUv(uint cascade, float2 localUv) {
    bool useAtlas;
    float2 tileOffset;
    float2 tileScale;
    cascadeAtlasTransform(cascade, useAtlas, tileOffset, tileScale);
    return tileOffset + localUv * tileScale;
}

float sampleCascadeAtlasDepth(uint cascade, bool useAtlas, float2 localUv,
                              float2 tileOffset, float2 tileScale) {
    if (useAtlas) {
        return shadowMap.SampleLevel(shadowSampler, tileOffset + localUv * tileScale, 0);
    }
    if (cascade == 0u) {
        return shadowMap.SampleLevel(shadowSampler, localUv, 0);
    }
    if (cascade == 1u) {
        return shadowMap1.SampleLevel(shadowSampler, localUv, 0);
    }
    return shadowMap2.SampleLevel(shadowSampler, localUv, 0);
}

float sampleCascadeDepth(uint cascade, float2 localUv) {
    bool useAtlas;
    float2 tileOffset;
    float2 tileScale;
    cascadeAtlasTransform(cascade, useAtlas, tileOffset, tileScale);
    return sampleCascadeAtlasDepth(cascade, useAtlas, localUv, tileOffset, tileScale);
}

// PCSS: blocker search followed by a variable-penumbra spiral, mirroring
// `DirectionalShadowMap::visibilityPcss`. `shadowFilterParameters` carries
// (lightSize, blockerSearchRadius, samples, maxPenumbra).
float cascadePcss(uint cascade, float2 uv, float compare) {
    bool useAtlas;
    float2 tileOffset;
    float2 tileScale;
    cascadeAtlasTransform(cascade, useAtlas, tileOffset, tileScale);
    const int samples = max(int(shadowFilterParameters.z + 0.5), 1);
    const float lightSize = max(shadowFilterParameters.x, 0.0);
    const float searchRadius = max(shadowFilterParameters.y, 0.0);
    const float maxPenumbra = max(shadowFilterParameters.w, 0.0);
    float blockerSum = 0.0;
    uint blockers = 0u;
    for (int i = 0; i < samples; ++i) {
        const float angle = float(i) * 2.39996323;
        const float distance = searchRadius * sqrt((float(i) + 0.5) / float(samples));
        const float2 sampleUv = clamp(uv + float2(cos(angle), sin(angle)) * distance,
                                      float2(0.0, 0.0), float2(1.0, 1.0));
        const float stored = sampleCascadeAtlasDepth(cascade, useAtlas, sampleUv,
                                                     tileOffset, tileScale);
        if (stored < compare) {
            blockerSum += stored;
            ++blockers;
        }
    }
    if (blockers == 0u) {
        return 1.0;
    }
    const float averageBlocker = blockerSum / float(blockers);
    const float penumbra = min(maxPenumbra,
        lightSize * max(compare - averageBlocker, 0.0) / max(averageBlocker, 1e-4));
    float lit = 0.0;
    for (int i = 0; i < samples; ++i) {
        const float angle = float(i) * 2.39996323;
        const float distance = penumbra * sqrt((float(i) + 0.5) / float(samples));
        const float2 sampleUv = clamp(uv + float2(cos(angle), sin(angle)) * distance,
                                      float2(0.0, 0.0), float2(1.0, 1.0));
        const float stored = sampleCascadeAtlasDepth(cascade, useAtlas, sampleUv,
                                                     tileOffset, tileScale);
        if (compare <= stored) {
            lit += 1.0;
        }
    }
    return lit / float(samples);
}

// VSM: 3x3 depth-moment estimate over the regular depth map, mirroring
// `DirectionalShadowMap::visibilityVsm`. `shadowFilterParameters` carries
// (minVariance, lightBleedReduction, 0, 0).
float cascadeVsm(uint cascade, float2 uv, float compare, float texel) {
    bool useAtlas;
    float2 tileOffset;
    float2 tileScale;
    cascadeAtlasTransform(cascade, useAtlas, tileOffset, tileScale);
    float sum = 0.0;
    float squareSum = 0.0;
    float count = 0.0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            const float2 sampleUv = clamp(uv + float2(float(x), float(y)) * texel,
                                          float2(0.0, 0.0), float2(1.0, 1.0));
            const float stored = sampleCascadeAtlasDepth(cascade, useAtlas, sampleUv,
                                                         tileOffset, tileScale);
            sum += stored;
            squareSum += stored * stored;
            count += 1.0;
        }
    }
    const float mean = sum / count;
    const float variance = max(squareSum / count - mean * mean,
                               max(shadowFilterParameters.x, 1e-8));
    if (compare <= mean) {
        return 1.0;
    }
    const float delta = compare - mean;
    const float pMax = variance / (variance + delta * delta);
    const float bleed = clamp(shadowFilterParameters.y, 0.0, 0.9);
    const float p = (pMax - bleed) / max(1.0 - bleed, 1e-4);
    return clamp(p, 0.0, 1.0);
}

// Interleaved-gradient rotation for the PCF grid: a screen-space-stable per-pixel rotation breaks
// the regular texel-grid stair steps into a finer, less jagged edge pattern without temporal noise.
float2 pcfRotatedOffset(float2 offset, float2 screenPosition) {
    const float noise = frac(52.9829189 * frac(
        dot(screenPosition, float2(0.06711056, 0.00583715))));
    const float angle = noise * 6.2831853;
    const float sine = sin(angle);
    const float cosine = cos(angle);
    return float2(offset.x * cosine - offset.y * sine,
                  offset.x * sine + offset.y * cosine);
}

// Direct-light visibility from one cascade: the transcription of
// `DirectionalShadowMap::visibility`, term for term. The receiver is projected with the light
// camera, the bias is subtracted in light-space depth units (`z` normal, `w` slope-scaled), and a
// 2x2 bilinear-weighted PCF footprint is compared. Outside the map, behind the light, or with no
// map bound, the answer is 1: "not proven shadowed" is lit.
float cascadeVisibility(float3 world, float nDotL, uint cascade, float2 screenPosition) {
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
    const uint filterMode = uint(shadowQuality.w + 0.5);
    if (filterMode == 1u) {
        return cascadePcss(cascade, uv, compare);
    }
    if (filterMode == 2u) {
        return cascadeVsm(cascade, uv, compare, texel);
    }
    bool useAtlas;
    float2 tileOffset;
    float2 tileScale;
    cascadeAtlasTransform(cascade, useAtlas, tileOffset, tileScale);
    const int grid = max(int(shadowQuality.x + 0.5), 2);
    if (grid > 2) {
        const int half = (grid - 1) / 2;
        const float noise = frac(52.9829189 * frac(
            dot(screenPosition, float2(0.06711056, 0.00583715))));
        const float angle = noise * 6.2831853;
        const float sine = sin(angle);
        const float cosine = cos(angle);
        const float2 stepX = float2(cosine, sine) * texel;
        const float2 stepY = float2(-sine, cosine) * texel;
        float lit = 0.0;
        for (int y = -half; y <= half; ++y) {
            const float2 rowUv = uv + float(y) * stepY;
            for (int x = -half; x <= half; ++x) {
                const float2 sampleUv = clamp(rowUv + float(x) * stepX,
                                              float2(0.0, 0.0), float2(1.0, 1.0));
                const float stored = sampleCascadeAtlasDepth(cascade, useAtlas, sampleUv,
                                                             tileOffset, tileScale);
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
            const float stored = sampleCascadeAtlasDepth(cascade, useAtlas, sampleUv,
                                                         tileOffset, tileScale);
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
float shadowVisibility(float3 world, float nDotL, float2 screenPosition) {
    if (shadowParameters.x < 0.5) {
        return 1.0;
    }
    const uint cascadeCount = shadowCascadeSplits.z < 1.5 ? 1u
        : (shadowCascadeSplits.z < 2.5 ? 2u : 3u);
    if (cascadeCount <= 1u) {
        return cascadeVisibility(world, nDotL, 0u, screenPosition);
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
    const float primaryVisibility =
        cascadeVisibility(world, nDotL, primary, screenPosition);
    if (blend <= 0.0) {
        return primaryVisibility;
    }
    return lerp(primaryVisibility,
                cascadeVisibility(world, nDotL, secondary, screenPosition), blend);
}

float spotVisibility(float3 world, float nDotL, uint lightIndex) {
    for (uint slot = 0u; slot < kSpotShadowSlots; ++slot) {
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
        // Spot slots tile a 2x2 atlas row-major from the top-left; the shader maps the slot the
        // same way `spotShadowAtlasTile` records it.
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
    for (uint slot = 0u; slot < kPointShadowSlots; ++slot) {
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
        // Each point light owns a 3x2 face block inside the 6x4 multi-light atlas; blocks are
        // laid out row-major from the top-left in the same order as `pointShadowArrayAtlasTile`.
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

#endif // LOTTE_SHADOW_VISIBILITY_HLSL
