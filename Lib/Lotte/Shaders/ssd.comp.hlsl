// Screen Space Displacement (SSD) compute pass.
//
// Displaces flat/low-poly G-buffer geometry in screen space along its geometric normal using
// either an explicit height map (t4) or a shadow-invariant local micro-relief derived from the
// rendered scene luminance. Writes displaced HDR colour (u0), displaced Z-buffer depth (u1, R32F),
// displaced geometric normal (u2), and displaced ambient (u3) so downstream SSAO, fog, DOF, and
// silhouette occlusion operate on the displaced surface.
//
// Stage A raymarches inward/upward across interior pixels (`baseDepth < 1`) along the projected
// normal displacement vector to shift surface detail, darken crevices, and update clip depth.
// Stage B probes surrounding pixels around silhouettes (sky or farther background) to extrude
// foreground peaks outward past low-poly polygon edges.

#include "luminance.hlsl"

[[vk::binding(0, 0)]] Texture2D<float4> sceneColour : register(t0);
[[vk::binding(1, 0)]] Texture2D<float> sceneDepth : register(t1);
[[vk::binding(2, 0)]] Texture2D<float4> sceneNormal : register(t2);
[[vk::binding(3, 0)]] Texture2D<float4> sceneAmbient : register(t3);
[[vk::binding(4, 0)]] Texture2D<float4> heightTexture : register(t4);
[[vk::binding(0, 1)]] SamplerState ssdSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer SsdConstants : register(b0) {
    column_major float4x4 inverseViewProjection;
    column_major float4x4 viewProjection;
    float4 parameters;       // x scale, y steps, z maxScreenPixels, w creviceOcclusion
    float4 texelSize;        // x 1/W, y 1/H, z yUpFlag (1 GL, 0 VK), w edgeFade
    float4 fadeAndFlags;     // x fadeStart, y fadeEnd, z hasHeightMap, w silhouetteProtrusion
    float4 silhouetteParams; // x silhouetteThreshold, y width, z height, w reserved
};

[[vk::binding(0, 4)]] RWTexture2D<float4> destinationColor : register(u0);
[[vk::binding(1, 4)]] RWTexture2D<float> destinationDepth : register(u1);
[[vk::binding(2, 4)]] RWTexture2D<float4> destinationNormal : register(u2);
[[vk::binding(3, 4)]] RWTexture2D<float4> destinationAmbient : register(u3);

float2 sampleUvOf(float2 topLeftUv) {
    return texelSize.z > 0.5 ? float2(topLeftUv.x, 1.0 - topLeftUv.y) : topLeftUv;
}

float3 worldAt(float2 topLeftUv, float depth) {
    const float2 ndc = float2(topLeftUv.x * 2.0 - 1.0, 1.0 - topLeftUv.y * 2.0);
    const float4 world = mul(inverseViewProjection, float4(ndc, depth, 1.0));
    return world.xyz / max(abs(world.w), 1e-6);
}

// Projects a world-space point into `(topLeftUv.x, topLeftUv.y, clipDepth)`.
float3 projectTopLeft(float3 worldPos) {
    const float4 clip = mul(viewProjection, float4(worldPos, 1.0));
    const float w = max(abs(clip.w), 1e-6);
    const float3 ndc = clip.xyz / w;
    return float3(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5, saturate(ndc.z));
}

float edgeFadeFactor(float2 topLeftUv, float border) {
    if (border <= 1e-5) {
        return 1.0;
    }
    const float minEdge = min(min(topLeftUv.x, 1.0 - topLeftUv.x),
                              min(topLeftUv.y, 1.0 - topLeftUv.y));
    return saturate(minEdge / border);
}

float distanceFadeFactor(float distance, float fadeStart, float fadeEnd) {
    if (fadeEnd <= fadeStart) {
        return distance <= fadeEnd ? 1.0 : 0.0;
    }
    return 1.0 - saturate((distance - fadeStart) / (fadeEnd - fadeStart));
}

float2 clampDeltaUv(float2 deltaUv, float maxPixels) {
    const float2 invTexel = float2(silhouetteParams.y, silhouetteParams.z);
    const float pixelLength = length(deltaUv * invTexel);
    if (pixelLength > maxPixels && pixelLength > 1e-5) {
        return deltaUv * (maxPixels / pixelLength);
    }
    return deltaUv;
}

float compressedLuma(float3 colour) {
    const float l = max(rec709Luminance(colour), 0.0);
    return l / (1.0 + l);
}

// Per-pixel SSD eligibility weight in [0, 1].
// `fadeAndFlags.z`: 0 = standalone luminance fallback, 1 = explicit R height map,
// 2 = G-buffer `surfaceData` (x = transmission, z = height, w = SSD weight).
float evalWeight(float2 topLeftUv) {
    if (fadeAndFlags.z > 1.5) {
        const float4 sd = heightTexture.SampleLevel(ssdSampler, sampleUvOf(topLeftUv), 0);
        return sd.x > 1e-4 ? 0.0 : saturate(sd.w);
    }
    return 1.0;
}

// Shadow-invariant local micro-relief derived from a depth-gated 4-tap cross filter, the
// explicit height texture (mode 1), or G-buffer `surfaceData.z` (mode 2).
float evalHeight(float2 topLeftUv, float refDepth) {
    const float2 sampleUv = sampleUvOf(topLeftUv);
    if (fadeAndFlags.z > 1.5) {
        return saturate(heightTexture.SampleLevel(ssdSampler, sampleUv, 0).z);
    }
    if (fadeAndFlags.z > 0.5) {
        return saturate(heightTexture.SampleLevel(ssdSampler, sampleUv, 0).r);
    }
    const float center = compressedLuma(sceneColour.SampleLevel(ssdSampler, sampleUv, 0).rgb);
    const float stepPx = 3.0;
    const float2 offsets[4] = {
        float2(stepPx * texelSize.x, 0.0),
        float2(-stepPx * texelSize.x, 0.0),
        float2(0.0, stepPx * texelSize.y),
        float2(0.0, -stepPx * texelSize.y)
    };
    const float depthGate = max(0.01 * max(1.0 - refDepth, 0.02), 1e-4);
    float sum = 0.0;
    float weight = 0.0;
    [unroll] for (int i = 0; i < 4; ++i) {
        const float2 nUv = saturate(topLeftUv + offsets[i]);
        const float2 nSample = sampleUvOf(nUv);
        const float nDepth = sceneDepth.SampleLevel(ssdSampler, nSample, 0);
        if (abs(nDepth - refDepth) <= depthGate) {
            sum += compressedLuma(sceneColour.SampleLevel(ssdSampler, nSample, 0).rgb);
            weight += 1.0;
        }
    }
    const float avg = weight > 0.0 ? (sum / weight) : center;
    return saturate(0.5 + (center - avg) * 3.5 + (center - 0.5) * 0.45);
}

bool validUv(float2 uv) {
    return all(uv >= float2(0.0, 0.0)) && all(uv <= float2(1.0, 1.0));
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const uint2 targetSize = uint2(round(silhouetteParams.y), round(silhouetteParams.z));
    if (pixel.x >= targetSize.x || pixel.y >= targetSize.y) {
        return;
    }
    const float2 uv0 = float2((pixel.x + 0.5) * texelSize.x, 1.0 - (pixel.y + 0.5) * texelSize.y);
    const float2 topLeftUv = texelSize.z > 0.5 ? uv0 : float2(uv0.x, 1.0 - uv0.y);
    const float2 baseSampleUv = sampleUvOf(topLeftUv);

    const float4 baseColourSample = sceneColour.SampleLevel(ssdSampler, baseSampleUv, 0);
    const float baseDepth = sceneDepth.SampleLevel(ssdSampler, baseSampleUv, 0);
    const float4 baseNormalSample = sceneNormal.SampleLevel(ssdSampler, baseSampleUv, 0);
    const float4 baseAmbientSample = sceneAmbient.SampleLevel(ssdSampler, baseSampleUv, 0);

    float3 bestColour = baseColourSample.rgb;
    float bestDepth = baseDepth;
    float4 bestNormalEncoded = baseNormalSample;
    float4 bestAmbient = baseAmbientSample;

    const float scale = max(parameters.x, 0.0);
    const uint stepCount = uint(clamp(round(parameters.y), 4.0, 32.0));
    const float maxPixels = max(parameters.z, 1.0);
    const float creviceOcclusion = saturate(parameters.w);
    const float border = max(texelSize.w, 0.0);
    const float fadeStart = fadeAndFlags.x;
    const float fadeEnd = fadeAndFlags.y;
    const float silhouetteThreshold = max(silhouetteParams.x, 0.01);

    const float3 cameraWorld = worldAt(float2(0.5, 0.5), 0.0);
    const float screenEdgeFade = edgeFadeFactor(topLeftUv, border);

    const float baseWeight = evalWeight(topLeftUv);

    // Stage A: Interior surface raymarch along the projected geometric normal.
    if (scale > 1e-5 && baseDepth < 0.999999 && screenEdgeFade > 1e-4 && baseWeight > 1e-4) {
        const float3 rawNormal = baseNormalSample.rgb * 2.0 - 1.0;
        if (dot(rawNormal, rawNormal) > 1e-6) {
            const float3 baseNormal = normalize(rawNormal);
            const float3 baseWorld = worldAt(topLeftUv, baseDepth);
            const float viewDistance = length(baseWorld - cameraWorld);
            const float effScale = scale * baseWeight * screenEdgeFade
                * distanceFadeFactor(viewDistance, fadeStart, fadeEnd);
            if (effScale > 1e-5) {
                const float3 tipProj = projectTopLeft(baseWorld + baseNormal * effScale);
                const float2 deltaUv = clampDeltaUv(tipProj.xy - topLeftUv, maxPixels);
                const float pixelLen = length(deltaUv * float2(silhouetteParams.y, silhouetteParams.z));
                if (pixelLen > 0.25) {
                    const float depthTol = max(effScale * 4.0, silhouetteThreshold);
                    bool hit = false;
                    float hitT = 0.0;
                    float prevT = 1.0;
                    float2 hitUv = topLeftUv;
                    [loop] for (uint i = 0u; i <= stepCount; ++i) {
                        const float t = 1.0 - float(i) / float(stepCount);
                        const float2 candUv = topLeftUv - deltaUv * t;
                        if (!validUv(candUv)) {
                            prevT = t;
                            continue;
                        }
                        if (evalWeight(candUv) <= 1e-4) {
                            prevT = t;
                            continue;
                        }
                        const float candDepth = sceneDepth.SampleLevel(ssdSampler, sampleUvOf(candUv), 0);
                        if (candDepth >= 0.999999) {
                            prevT = t;
                            continue;
                        }
                        const float3 candWorld = worldAt(candUv, candDepth);
                        if (abs(length(candWorld - cameraWorld) - viewDistance) > depthTol) {
                            prevT = t;
                            continue;
                        }
                        const float candHeight = evalHeight(candUv, candDepth);
                        if (candHeight >= t) {
                            // Refine intersection with 4 binary-search iterations.
                            float lo = t;
                            float hi = prevT;
                            float bestT = t;
                            float2 bestUv = candUv;
                            [unroll] for (int refine = 0; refine < 4; ++refine) {
                                const float mid = 0.5 * (lo + hi);
                                const float2 midUv = topLeftUv - deltaUv * mid;
                                if (!validUv(midUv) || evalWeight(midUv) <= 1e-4) {
                                    hi = mid;
                                    continue;
                                }
                                const float midDepth = sceneDepth.SampleLevel(
                                    ssdSampler, sampleUvOf(midUv), 0);
                                if (midDepth < 0.999999 && evalHeight(midUv, midDepth) >= mid) {
                                    bestT = mid;
                                    bestUv = midUv;
                                    lo = mid;
                                } else {
                                    hi = mid;
                                }
                            }
                            hit = true;
                            hitT = bestT;
                            hitUv = bestUv;
                            break;
                        }
                        prevT = t;
                    }
                    if (hit) {
                        const float2 hitSampleUv = sampleUvOf(hitUv);
                        const float hitBaseDepth = sceneDepth.SampleLevel(ssdSampler, hitSampleUv, 0);
                        const float4 hitNormalEnc = sceneNormal.SampleLevel(ssdSampler, hitSampleUv, 0);
                        const float3 hitRawN = hitNormalEnc.rgb * 2.0 - 1.0;
                        const float3 hitNormal = dot(hitRawN, hitRawN) > 1e-6
                            ? normalize(hitRawN) : baseNormal;
                        const float3 hitWorld = worldAt(hitUv, hitBaseDepth)
                            + hitNormal * (hitT * effScale);
                        const float3 hitProj = projectTopLeft(hitWorld);
                        const float crevice = lerp(1.0 - creviceOcclusion, 1.0, saturate(hitT));
                        bestColour = sceneColour.SampleLevel(ssdSampler, hitSampleUv, 0).rgb * crevice;
                        bestAmbient = sceneAmbient.SampleLevel(ssdSampler, hitSampleUv, 0);
                        bestAmbient.rgb *= crevice;
                        bestNormalEncoded = hitNormalEnc;
                        bestDepth = min(baseDepth, hitProj.z);
                    }
                }
            }
        }
    }

    // Stage B: Outward silhouette protrusion over sky or farther background.
    if (scale > 1e-5 && fadeAndFlags.w > 0.5 && screenEdgeFade > 1e-4) {
        const float2 dirs[8] = {
            float2(1.0, 0.0), float2(-1.0, 0.0), float2(0.0, 1.0), float2(0.0, -1.0),
            float2(0.70710678, 0.70710678), float2(-0.70710678, 0.70710678),
            float2(0.70710678, -0.70710678), float2(-0.70710678, -0.70710678)
        };
        float nearestDepth = bestDepth;
        bool foundProbe = false;
        float2 probeUvBest = topLeftUv;
        float2 probeDeltaBest = float2(0.0, 0.0);
        float probeScaleBest = 0.0;
        float probeDistBest = 0.0;
        float3 probeNormalBest = float3(0.0, 1.0, 0.0);

        [loop] for (int ring = 0; ring < 2; ++ring) {
            const float radiusPx = (ring == 0 ? 0.5 : 1.0) * maxPixels;
            [loop] for (int d = 0; d < 8; ++d) {
                const float2 probeUv = topLeftUv + dirs[d] * (radiusPx * texelSize.xy);
                if (!validUv(probeUv)) {
                    continue;
                }
                const float2 pSample = sampleUvOf(probeUv);
                const float pDepth = sceneDepth.SampleLevel(ssdSampler, pSample, 0);
                if (pDepth >= 0.999999 || pDepth >= nearestDepth - 1e-4) {
                    continue;
                }
                const float3 pRawN = sceneNormal.SampleLevel(ssdSampler, pSample, 0).rgb * 2.0 - 1.0;
                if (dot(pRawN, pRawN) <= 1e-6) {
                    continue;
                }
                const float3 pNormal = normalize(pRawN);
                const float3 pWorld = worldAt(probeUv, pDepth);
                const float pDist = length(pWorld - cameraWorld);
                const float pWeight = evalWeight(probeUv);
                if (pWeight <= 1e-4) {
                    continue;
                }
                const float pScale = scale * pWeight * edgeFadeFactor(probeUv, border)
                    * distanceFadeFactor(pDist, fadeStart, fadeEnd);
                if (pScale <= 1e-5) {
                    continue;
                }
                const float3 pTip = projectTopLeft(pWorld + pNormal * pScale);
                const float2 pDelta = clampDeltaUv(pTip.xy - probeUv, maxPixels);
                const float deltaLenSq = dot(pDelta, pDelta);
                if (deltaLenSq <= 1e-10) {
                    continue;
                }
                const float2 toCurrent = topLeftUv - probeUv;
                const float proj = dot(toCurrent, pDelta);
                if (proj > 0.0 && dot(toCurrent, toCurrent) <= deltaLenSq) {
                    nearestDepth = pDepth;
                    foundProbe = true;
                    probeUvBest = probeUv;
                    probeDeltaBest = pDelta;
                    probeScaleBest = pScale;
                    probeDistBest = pDist;
                    probeNormalBest = pNormal;
                }
            }
        }

        if (foundProbe) {
            const float depthTol = max(probeScaleBest * 4.0, silhouetteThreshold);
            const float deltaLenSq = max(dot(probeDeltaBest, probeDeltaBest), 1e-10);
            const uint silSteps = min(stepCount, 16u);
            [loop] for (uint i = 0u; i <= silSteps; ++i) {
                const float t = 1.0 - float(i) / float(silSteps);
                const float2 candUv = topLeftUv - probeDeltaBest * t;
                if (!validUv(candUv) || evalWeight(candUv) <= 1e-4) {
                    continue;
                }
                const float candDepth = sceneDepth.SampleLevel(ssdSampler, sampleUvOf(candUv), 0);
                if (candDepth >= 0.999999) {
                    continue;
                }
                const float candDist = length(worldAt(candUv, candDepth) - cameraWorld);
                if (abs(candDist - probeDistBest) > depthTol) {
                    continue;
                }
                const float candHeight = evalHeight(candUv, candDepth);
                if (candHeight >= t) {
                    // Refine protruding hit depth with 4 binary-search steps.
                    float lo = t;
                    float hi = min(1.0, t + 1.0 / float(silSteps));
                    float bestT = t;
                    float2 bestUv = candUv;
                    [unroll] for (int refine = 0; refine < 4; ++refine) {
                        const float mid = 0.5 * (lo + hi);
                        const float2 midUv = topLeftUv - probeDeltaBest * mid;
                        if (!validUv(midUv) || evalWeight(midUv) <= 1e-4) {
                            hi = mid;
                            continue;
                        }
                        const float midDepth = sceneDepth.SampleLevel(
                            ssdSampler, sampleUvOf(midUv), 0);
                        if (midDepth < 0.999999 && evalHeight(midUv, midDepth) >= mid) {
                            bestT = mid;
                            bestUv = midUv;
                            lo = mid;
                        } else {
                            hi = mid;
                        }
                    }
                    const float2 hitSampleUv = sampleUvOf(bestUv);
                    const float hitBaseDepth = sceneDepth.SampleLevel(ssdSampler, hitSampleUv, 0);
                    const float4 hitNormalEnc = sceneNormal.SampleLevel(ssdSampler, hitSampleUv, 0);
                    const float3 hitRawN = hitNormalEnc.rgb * 2.0 - 1.0;
                    const float3 hitNormal = dot(hitRawN, hitRawN) > 1e-6
                        ? normalize(hitRawN) : probeNormalBest;
                    const float3 hitWorld = worldAt(bestUv, hitBaseDepth)
                        + hitNormal * (bestT * probeScaleBest);
                    const float3 hitProj = projectTopLeft(hitWorld);
                    // Only overwrite when the extruded silhouette is genuinely in front.
                    if (hitProj.z < bestDepth) {
                        const float crevice = lerp(1.0 - creviceOcclusion, 1.0, saturate(bestT));
                        bestColour = sceneColour.SampleLevel(ssdSampler, hitSampleUv, 0).rgb * crevice;
                        bestAmbient = sceneAmbient.SampleLevel(ssdSampler, hitSampleUv, 0);
                        bestAmbient.rgb *= crevice;
                        bestNormalEncoded = hitNormalEnc;
                        bestDepth = hitProj.z;
                    }
                    break;
                }
            }
            (void)probeUvBest;
            (void)deltaLenSq;
        }
    }

    destinationColor[pixel] = float4(bestColour, baseColourSample.a);
    destinationDepth[pixel] = bestDepth;
    destinationNormal[pixel] = bestNormalEncoded;
    destinationAmbient[pixel] = bestAmbient;
}
