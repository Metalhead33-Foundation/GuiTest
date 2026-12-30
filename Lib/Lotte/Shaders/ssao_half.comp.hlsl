// Half-resolution normal-oriented SSAO pass.
//
// Evaluates the same world-space hemisphere estimators as `ssao.comp.hlsl` (golden-angle spiral,
// HBAO, SAO, GTAO) at half resolution and writes `float4(ao, centreDepth, 0.0, 1.0)` for
// `ssao_upsample.comp.hlsl` to bilaterally upsample and composite onto the full-res scene colour.
//
// Note: `worldAt` reads `inverseViewProjection` directly from constant memory and uses
// `SampleLevel` (not `texelFetch`) to keep VGPR occupancy high on NVIDIA architectures.

[[vk::binding(0, 0)]] Texture2D<float> sceneDepth : register(t0);
[[vk::binding(1, 0)]] Texture2D<float4> sceneNormal : register(t1);
[[vk::binding(0, 1)]] SamplerState aoSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer AoConstants : register(b0) {
    column_major float4x4 inverseViewProjection;
    column_major float4x4 viewProjection;
    float4 parameters;  // x maximum half-res pixel radius, y strength, z world bias, w sample count
    float4 texelSize;   // x/y one half-res texel, z y-flip, w world-space radius
    float4 variantInfo; // x variant, y directions, z rings per direction, w reserved
};

[[vk::binding(0, 4)]] RWTexture2D<float4> destinationImage : register(u0);

float3 worldAt(float2 topLeftUv, float depth) {
    const float2 ndc = float2(topLeftUv.x * 2.0 - 1.0, 1.0 - topLeftUv.y * 2.0);
    const float4 clip = float4(ndc, depth, 1.0);
    const float4 world = mul(inverseViewProjection, clip);
    return world.xyz / max(world.w, 1e-6);
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const uint2 targetSize = uint2(round(1.0 / max(texelSize.xy, float2(1e-6, 1e-6))));
    if (pixel.x >= targetSize.x || pixel.y >= targetSize.y) {
        return;
    }
    const float2 uv0 = float2((pixel.x + 0.5) * texelSize.x, 1.0 - (pixel.y + 0.5) * texelSize.y);
    const float2 topLeftUv = texelSize.z > 0.5 ? uv0 : float2(uv0.x, 1.0 - uv0.y);
    const float2 sampleUv = texelSize.z > 0.5
        ? float2(topLeftUv.x, 1.0 - topLeftUv.y) : topLeftUv;
    const float centreDepth = sceneDepth.SampleLevel(aoSampler, sampleUv, 0);
    if (centreDepth >= 0.999999) {
        destinationImage[pixel] = float4(1.0, centreDepth, 0.0, 1.0);
        return;
    }
    const float3 centreWorld = worldAt(topLeftUv, centreDepth);
    const float4 normalSample = sceneNormal.SampleLevel(aoSampler, sampleUv, 0);
    const float3 rawNormal = normalSample.rgb * 2.0 - 1.0;
    const float3 centreNormal = dot(rawNormal, rawNormal) > 1e-6
        ? normalize(rawNormal) : float3(0.0, 1.0, 0.0);

    static const float2 offsets[24] = {
        float2(0.13, 0.00), float2(-0.16, 0.15), float2(0.02, -0.28),
        float2(0.20, 0.27), float2(-0.38, -0.07), float2(0.36, -0.23),
        float2(-0.12, 0.44), float2(-0.23, -0.44), float2(0.49, 0.18),
        float2(-0.51, 0.21), float2(0.25, -0.53), float2(0.18, 0.58),
        float2(-0.55, -0.32), float2(0.64, -0.14), float2(-0.39, 0.56),
        float2(-0.09, -0.70), float2(0.56, 0.47), float2(-0.75, 0.03),
        float2(0.55, -0.54), float2(-0.04, 0.79), float2(-0.52, -0.62),
        float2(0.83, 0.11), float2(-0.70, 0.49), float2(0.19, -0.85)
    };
    const float worldRadius = max(texelSize.w, 0.01f);
    const float worldRadiusSq = worldRadius * worldRadius;
    const float invWorldRadius = 1.0 / worldRadius;
    const float bias = max(parameters.z, 0.0f);
    const float biasSq = bias * bias;
    const uint sampleCount = uint(clamp(parameters.w, 1.0, 24.0));
    const float4 centreClip = mul(viewProjection, float4(centreWorld, 1.0));
    const float centreW = max(abs(centreClip.w), 1e-4);
    const float resolutionY = 1.0 / max(texelSize.y, 1e-6);
    const float projectedRadius = worldRadius * 0.5 * resolutionY *
        abs(viewProjection[1][1]) / centreW;
    const float pixelRadius = clamp(projectedRadius, 1.0, max(parameters.x, 1.0));
    float ao = 1.0;
    if (variantInfo.x < 0.5) {
        float occlusion = 0.0;
        [loop] for (uint sampleIndex = 0; sampleIndex < sampleCount; ++sampleIndex) {
            const float2 offset = offsets[sampleIndex] * texelSize.xy * pixelRadius;
            const float2 neighbourTopLeft = topLeftUv + offset;
            if (any(neighbourTopLeft < float2(0.0, 0.0)) || any(neighbourTopLeft > float2(1.0, 1.0))) {
                continue;
            }
            const float2 neighbourSampleUv = texelSize.z > 0.5
                ? float2(neighbourTopLeft.x, 1.0 - neighbourTopLeft.y) : neighbourTopLeft;
            const float neighbourDepth = sceneDepth.SampleLevel(aoSampler, neighbourSampleUv, 0);
            if (neighbourDepth >= 0.999999) {
                continue;
            }
            const float3 neighbourWorld = worldAt(neighbourTopLeft, neighbourDepth);
            const float3 toNeighbour = neighbourWorld - centreWorld;
            const float distSq = dot(toNeighbour, toNeighbour);
            if (distSq <= biasSq || distSq >= worldRadiusSq) {
                continue;
            }
            const float invDist = rsqrt(max(distSq, 1e-10));
            const float distance = distSq * invDist;
            const float hemisphere = dot(centreNormal, toNeighbour * invDist);
            if (hemisphere <= 0.0) {
                continue;
            }
            const float falloff = saturate(1.0 - distance * invWorldRadius);
            occlusion += saturate(hemisphere) * falloff;
        }
        ao = saturate(1.0 - parameters.y * occlusion / float(sampleCount));
    } else {
        const uint directions = uint(clamp(variantInfo.y, 1.0, 8.0));
        const uint rings = uint(clamp(variantInfo.z, 1.0, 4.0));
        const float3 clipNormal = mul(viewProjection, float4(centreNormal, 0.0)).xyz;
        const float2 rawScreenNormal = float2(clipNormal.x, clipNormal.y);
        const float2 screenNormal = dot(rawScreenNormal, rawScreenNormal) > 1e-12
            ? normalize(rawScreenNormal) : float2(1.0, 0.0);
        float occlusion = 0.0;
        float weightSum = 0.0;
        [loop] for (uint direction = 0; direction < directions; ++direction) {
            const float angle = float(direction) * 6.283185307179586 / float(directions);
            const float2 axis = float2(cos(angle), sin(angle));
            [loop] for (uint ring = 1; ring <= rings; ++ring) {
                const float t = float(ring) / float(rings);
                const float2 offset = axis * (t * pixelRadius) * texelSize.xy;
                const float2 neighbourTopLeft = topLeftUv + offset;
                if (any(neighbourTopLeft < float2(0.0, 0.0))
                    || any(neighbourTopLeft > float2(1.0, 1.0))) {
                    continue;
                }
                const float2 neighbourSampleUv = texelSize.z > 0.5
                    ? float2(neighbourTopLeft.x, 1.0 - neighbourTopLeft.y) : neighbourTopLeft;
                const float neighbourDepth = sceneDepth.SampleLevel(aoSampler, neighbourSampleUv, 0);
                if (neighbourDepth >= 0.999999) {
                    continue;
                }
                const float3 neighbourWorld = worldAt(neighbourTopLeft, neighbourDepth);
                const float3 toNeighbour = neighbourWorld - centreWorld;
                const float distSq = dot(toNeighbour, toNeighbour);
                if (distSq <= biasSq || distSq >= worldRadiusSq) {
                    continue;
                }
                const float invDist = rsqrt(max(distSq, 1e-10));
                const float distance = distSq * invDist;
                const float hemisphere = dot(centreNormal, toNeighbour * invDist);
                if (hemisphere <= 0.0) {
                    continue;
                }
                float weight = 1.0;
                if (variantInfo.x < 1.5) {
                    weight = max(0.0, dot(screenNormal, axis) + 0.5);
                } else if (variantInfo.x < 2.5) {
                    weight = (1.0 - t) * (1.0 - t);
                } else {
                    weight = max(0.0, 1.0 - t) * (0.5 + 0.5 * abs(axis.x));
                }
                const float separation = saturate(1.0 - distance * invWorldRadius);
                occlusion += saturate(hemisphere) * separation * weight;
                weightSum += weight;
            }
        }
        ao = saturate(1.0 - parameters.y * occlusion / max(weightSum, 1.0));
    }
    destinationImage[pixel] = float4(ao, centreDepth, 0.0, 1.0);
}
