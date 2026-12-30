// Tier-5 Clustered Deferred lighting resolve compute shader (`docs/SDK_ROADMAP.md` §7).
//
// Consumes the four MRT G-buffer attachments and scene depth written by `gbuffer.frag.hlsl`
// plus the directional sun and clustered punctual point/spot lights, sharing all GGX math
// with `lambert.frag.hlsl` through `pbr_shading.hlsl`.
#include "pbr_shading.hlsl"

[[vk::binding(0, 0)]] Texture2D<float4> gbufferAlbedoMetal : register(t0);
[[vk::binding(1, 0)]] Texture2D<float4> gbufferNormalRoughness : register(t1);
[[vk::binding(2, 0)]] Texture2D<float4> gbufferEmissiveAo : register(t2);
[[vk::binding(3, 0)]] Texture2D<float4> gbufferMeta : register(t3);
[[vk::binding(4, 0)]] Texture2D<float> sceneDepth : register(t4);
[[vk::binding(5, 0)]] Texture2D<float> shadowMap : register(t5);
[[vk::binding(6, 0)]] Texture2D<float> shadowMap1 : register(t6);
[[vk::binding(7, 0)]] Texture2D<float> shadowMap2 : register(t7);
[[vk::binding(8, 0)]] Texture2D<float> spotShadowMap : register(t8);
[[vk::binding(9, 0)]] Texture2D<float> pointShadowAtlas : register(t9);
[[vk::binding(0, 1)]] SamplerState gbufferSampler : register(s0);
[[vk::binding(1, 1)]] SamplerState shadowSampler : register(s1);

[[vk::binding(0, 2)]] cbuffer DeferredLightingConstants : register(b0) {
    column_major float4x4 inverseViewProjection;
    float4 cameraPosition;
    float4 lightDirection;    // xyz towards sun, w > 0 enabled
    float4 lightColour;       // rgb linear radiance
    float4 ambient;           // rgb linear ambient, w ambient shadow darkening strength in [0, 1]
    float4 viewportInfo;      // x width, y height, z yUp (1 GL / 0 VK), w depthZeroToOne (1/0)
    uint4 clusterGrid;        // x/y/z dims, w maxLightsPerCluster (0 = linear over all lights)
    float4 clusterSliceDepth; // x nearPlane, y farPlane, z logarithmic (>0.5), w punctualCount
    float4 clearColour;       // rgb background fallback for sky pixels
};

[[vk::binding(1, 2)]] cbuffer DeferredShadowConstants : register(b1) {
    column_major float4x4 lightViewProjection;
    column_major float4x4 lightViewProjection1;
    column_major float4x4 lightViewProjection2;
    float4 shadowParameters;       // x enabled, y one texel, z normal bias, w slope bias
    float4 shadowCascadeSplits;    // x/y first/second far, z count, w blend band fraction
    float4 shadowAtlas;            // x/y cascade atlas columns/rows, z spot columns, w point columns
    float4 shadowQuality;          // x PCF grid size, y spot rows, z point rows, w filter mode
    float4 shadowFilterParameters; // PCSS: lightSize, blockerRadius, samples, maxPenumbra; VSM: minVariance, bleed
    float4 spotShadowArrayParameters[4];
    column_major float4x4 spotShadowViewProjections[4];
    float4 pointShadowArrayParameters[4];
    column_major float4x4 pointShadowViewProjections[24];
};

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
        const int halfGrid = (grid - 1) / 2;
        const float noise = frac(52.9829189 * frac(
            dot(screenPosition, float2(0.06711056, 0.00583715))));
        const float angle = noise * 6.2831853;
        const float sine = sin(angle);
        const float cosine = cos(angle);
        const float2 stepX = float2(cosine, sine) * texel;
        const float2 stepY = float2(-sine, cosine) * texel;
        float lit = 0.0;
        for (int y = -halfGrid; y <= halfGrid; ++y) {
            const float2 rowUv = uv + float(y) * stepY;
            for (int x = -halfGrid; x <= halfGrid; ++x) {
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

[[vk::binding(0, 3)]] StructuredBuffer<float4> punctualLights : register(t0, space3);
[[vk::binding(1, 3)]] StructuredBuffer<uint> clusterCounts : register(t1, space3);
[[vk::binding(2, 3)]] StructuredBuffer<uint> clusterIndices : register(t2, space3);

[[vk::binding(0, 4)]] RWTexture2D<float4> destinationImage : register(u0);

float3 reconstructWorld(float2 topLeftUv, float depth) {
    const float clipZ = viewportInfo.w > 0.5 ? depth : (depth * 2.0 - 1.0);
    const float2 ndc = float2(topLeftUv.x * 2.0 - 1.0, 1.0 - topLeftUv.y * 2.0);
    const float4 world = mul(inverseViewProjection, float4(ndc, clipZ, 1.0));
    return world.xyz / max(abs(world.w), 1e-6);
}

uint selectCluster(float2 topLeftUv, float depth, float3 worldPos) {
    const uint cx = min(uint(saturate(topLeftUv.x) * float(clusterGrid.x)), clusterGrid.x - 1u);
    const uint cy = min(uint(saturate(1.0 - topLeftUv.y) * float(clusterGrid.y)), clusterGrid.y - 1u);
    float sliceFrac = saturate(depth);
    if (clusterSliceDepth.z > 0.5 && clusterSliceDepth.x > 0.0
        && clusterSliceDepth.y > clusterSliceDepth.x) {
        const float dist = max(length(worldPos - cameraPosition.xyz), clusterSliceDepth.x);
        const float denom = max(log(clusterSliceDepth.y / clusterSliceDepth.x), 1e-6);
        sliceFrac = saturate(log(dist / clusterSliceDepth.x) / denom);
    }
    const uint cz = min(uint(sliceFrac * float(clusterGrid.z)), clusterGrid.z - 1u);
    return (cz * clusterGrid.y + cy) * clusterGrid.x + cx;
}

float3 evaluatePunctual(uint lightIndex, float3 worldPos, float3 normal, float3 viewDir,
                        float3 albedo, float metallic, float roughness, float3 f0) {
    const uint base = lightIndex * 4u;
    const float4 posRange = punctualLights[base + 0u];
    const float4 colInt = punctualLights[base + 1u];
    const float4 dirKind = punctualLights[base + 2u];
    const float4 cone = punctualLights[base + 3u];

    const float3 toLight = posRange.xyz - worldPos;
    const float distSq = dot(toLight, toLight);
    if (distSq <= 1e-8) {
        return float3(0.0, 0.0, 0.0);
    }
    const float dist = sqrt(distSq);
    const float range = colInt.w;
    float rangeAtten = 1.0;
    if (range > 0.0) {
        if (dist >= range) {
            return float3(0.0, 0.0, 0.0);
        }
        const float ratio = dist / range;
        const float ratio2 = ratio * ratio;
        const float win = saturate(1.0 - ratio2 * ratio2);
        rangeAtten = win * win;
    }
    const float3 l = toLight / dist;
    const float nDotL = saturate(dot(normal, l));
    const float nDotV = saturate(dot(normal, viewDir));
    if (nDotL <= 0.0 || nDotV <= 0.0) {
        return float3(0.0, 0.0, 0.0);
    }
    float spotAtten = 1.0;
    if (dirKind.w > 0.5) {
        const float3 spotDir = normalizeOr(dirKind.xyz, float3(0.0, -1.0, 0.0));
        const float cosAngle = dot(-l, spotDir);
        const float denom = max(cone.x - cone.y, 1e-4);
        spotAtten = saturate((cosAngle - cone.y) / denom);
        spotAtten *= spotAtten;
        if (spotAtten <= 0.0) {
            return float3(0.0, 0.0, 0.0);
        }
    }

    const float punctualVis = dirKind.w > 0.5
        ? spotVisibility(worldPos, nDotL, lightIndex)
        : pointVisibility(worldPos, posRange.xyz, nDotL, lightIndex);
    if (punctualVis <= 0.0) {
        return float3(0.0, 0.0, 0.0);
    }

    const float attenuation = (posRange.w * rangeAtten * spotAtten * punctualVis) / max(distSq, 1e-4);
    const float3 h = normalizeOr(viewDir + l, normal);
    const float nDotH = saturate(dot(normal, h));
    const float vDotH = saturate(dot(viewDir, h));
    const float alpha = ggxAlpha(roughness);
    const float3 f = fresnelSchlick(vDotH, f0);
    const float3 spec = f * (distributionGgx(nDotH, alpha) * visibilitySmithGgx(nDotV, nDotL, alpha))
                      * specularMultiscatterScale(f0, integrateBrdf(nDotV, roughness));
    const float3 diff = (float3(1.0, 1.0, 1.0) - f) * (1.0 - metallic) * albedo * kPiInverse;
    return (diff + spec) * (colInt.rgb * (nDotL * attenuation));
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const uint2 targetSize = uint2(max(viewportInfo.x, 1.0), max(viewportInfo.y, 1.0));
    if (pixel.x >= targetSize.x || pixel.y >= targetSize.y) {
        return;
    }

    const float2 invSize = 1.0 / float2(targetSize);
    const float2 uv0 = float2((pixel.x + 0.5) * invSize.x, 1.0 - (pixel.y + 0.5) * invSize.y);
    const float2 topLeftUv = viewportInfo.z > 0.5 ? uv0 : float2(uv0.x, 1.0 - uv0.y);
    const float2 sampleUv = viewportInfo.z > 0.5 ? float2(topLeftUv.x, 1.0 - topLeftUv.y) : topLeftUv;

    const float depth = sceneDepth.SampleLevel(gbufferSampler, sampleUv, 0);
    if (depth >= 0.999999) {
        destinationImage[pixel] = float4(clearColour.rgb, 1.0);
        return;
    }

    const float4 rt0 = gbufferAlbedoMetal.SampleLevel(gbufferSampler, sampleUv, 0);
    const float4 rt1 = gbufferNormalRoughness.SampleLevel(gbufferSampler, sampleUv, 0);
    const float4 rt2 = gbufferEmissiveAo.SampleLevel(gbufferSampler, sampleUv, 0);
    const float4 rt3 = gbufferMeta.SampleLevel(gbufferSampler, sampleUv, 0);

    const float3 albedo = saturate(rt0.rgb);
    const float metallic = saturate(rt0.a);
    const float3 emissive = max(float3(0.0, 0.0, 0.0), rt2.rgb);
    if (rt3.z > 0.5) {
        destinationImage[pixel] = float4(albedo + emissive, 1.0);
        return;
    }

    const float3 worldPos = reconstructWorld(topLeftUv, depth);
    const float3 normal = normalizeOr(rt1.rgb * 2.0 - 1.0, float3(0.0, 1.0, 0.0));
    const float roughness = clamp(rt1.a, kMinRoughness, 1.0);
    const float ao = saturate(rt2.a);
    const float3 viewDir = normalizeOr(cameraPosition.xyz - worldPos, float3(0.0, 0.0, 1.0));
    const float3 f0 = lerp(float3(kDielectricF0, kDielectricF0, kDielectricF0), albedo, metallic);

    const float3 sunDir = normalizeOr(lightDirection.xyz, float3(0.0, 1.0, 0.0));
    const float sunNDotL = saturate(dot(normal, sunDir));
    const float ambientShadowStrength = saturate(ambient.w);
    const float sunVis = (lightDirection.w > 0.0 && (sunNDotL > 0.0 || ambientShadowStrength > 0.0))
        ? shadowVisibility(worldPos, sunNDotL, float2(pixel) + 0.5) : 1.0;
    const float3 sunRadiance = lightDirection.w > 0.0 ? lightColour.rgb * sunVis : float3(0.0, 0.0, 0.0);
    const float ambientScale = ambientShadowStrength > 0.0
        ? lerp(1.0, sunVis, ambientShadowStrength) : 1.0;
    const float3 multiAo = multiBounceAO(ao, albedo);
    float3 colour = shadeDirectionalPbr(albedo, metallic, roughness, normal, viewDir,
                                        lightDirection.xyz, sunRadiance,
                                        ambient.rgb * ambientScale * multiAo, 1.0);

    const uint punctualCount = uint(max(clusterSliceDepth.w, 0.0) + 0.5);
    if (punctualCount > 0u) {
        if (clusterGrid.w > 0u && clusterGrid.x > 0u && clusterGrid.y > 0u && clusterGrid.z > 0u) {
            const uint cell = selectCluster(topLeftUv, depth, worldPos);
            const uint count = min(clusterCounts[cell], clusterGrid.w);
            const uint baseOffset = cell * clusterGrid.w;
            for (uint i = 0u; i < count; ++i) {
                const uint lightIdx = clusterIndices[baseOffset + i];
                if (lightIdx < punctualCount) {
                    colour += evaluatePunctual(lightIdx, worldPos, normal, viewDir,
                                               albedo, metallic, roughness, f0);
                }
            }
        } else {
            for (uint i = 0u; i < punctualCount; ++i) {
                colour += evaluatePunctual(i, worldPos, normal, viewDir,
                                           albedo, metallic, roughness, f0);
            }
        }
    }

    colour += emissive;
    destinationImage[pixel] = float4(colour, 1.0);
}
