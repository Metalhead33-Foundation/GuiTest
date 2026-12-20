// Direct-light shadow visibility: the transcription of `DirectionalShadowMap::visibility` and its
// spot/point siblings, shared by the forward shader (`lambert.frag.hlsl`) and the water surface
// (`water.frag.hlsl`).
//
// Binding slots are the forward pass's: the three cascade maps at set 0 slots 0, 7 and 8, the spot
// map at 9, the point-light face atlas at 11 and the nearest/clamp shadow sampler at set 1 slot 0.
// A pass that includes this header binds those slots (`ForwardPass`, `WaterPass`). Every lookup
// returns 1 ("not proven shadowed") when its `*ShadowParameters.x` flag is 0, so a 1x1 fallback
// keeps the pipeline complete without a map.
#ifndef LOTTE_SHADOW_VISIBILITY_HLSL
#define LOTTE_SHADOW_VISIBILITY_HLSL

#include "frame_constants.hlsl"

[[vk::binding(0, 0)]] Texture2D<float> shadowMap : register(t0);
[[vk::binding(7, 0)]] Texture2D<float> shadowMap1 : register(t9);
[[vk::binding(8, 0)]] Texture2D<float> shadowMap2 : register(t10);
[[vk::binding(9, 0)]] Texture2D<float> spotShadowMap : register(t11);
[[vk::binding(11, 0)]] Texture2D<float> pointShadowAtlas : register(t13);
[[vk::binding(0, 1)]] SamplerState shadowSampler : register(s0);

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
    // Row-major from the atlas's top-left cell, expressed in uv space where v grows upward: the
    // tile of face f starts at column `f % 3` and row `f / 3`, so its v offset is 1 - row / 2.
    // `sampleUv` stays a half texel inside the cell, so the nearest fetch never leaves the tile.
    const float2 tile = float2(float(face % 3u), 1.0 - float(face / 3u));
    float lit = 0.0;
    [unroll] for (int y = 0; y < 2; ++y) {
        [unroll] for (int x = 0; x < 2; ++x) {
            const float2 sampleUv = (base + float2(x, y) + 0.5) * texel;
            const float2 atlasUv = (tile + sampleUv) / float2(3.0, 2.0);
            const float stored = pointShadowAtlas.SampleLevel(shadowSampler, atlasUv, 0);
            const float wx = x == 0 ? 1.0 - blend.x : blend.x;
            const float wy = y == 0 ? 1.0 - blend.y : blend.y;
            lit += wx * wy * (compare <= stored ? 1.0 : 0.0);
        }
    }
    return lit;
}

#endif // LOTTE_SHADOW_VISIBILITY_HLSL
