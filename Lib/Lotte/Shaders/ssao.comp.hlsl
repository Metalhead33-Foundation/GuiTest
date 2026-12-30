// Normal-oriented SSAO. The pass reconstructs world positions from the scene's depth attachment,
// reads the forward pass's geometric-normal G-buffer attachment and runs a hemisphere test over a
// short spiral of neighbours. The output is the AO-modulated linear scene colour.
//
// `variantInfo.x` selects the estimator (`SsaoSettings::variant`, `SsaoVariant`):
//   0  the golden-angle spiral (`Material::computeOcclusion`, the default)
//   1  HBAO - horizon estimate weighted by the screen-plane orientation: max(0, dot(n, axis) + 0.5)
//   2  SAO  - the same horizon estimate with the (1 - t)^2 radius falloff
//   3  GTAO - the same with (1 - t) * (0.5 + 0.5 * |axis.x|), the cosine weight
// The variants mirror `SsaoDetail::horizonEstimate`'s direction/ring structure (`variantInfo.y`
// directions, `variantInfo.z` rings) and differ in the weight a sample gets. The separation stays
// WORLD space, like the spiral: the CPU reference's normalized-depth bias is unusable at this
// pass's near/far ratio. `screenNormal` is the view-space direction of the geometric normal
// (the clip-space image of the normal, whose xy is the screen-plane normal).
//
// The occlusion test is deliberately in WORLD space, not normalized-depth space: the camera far
// plane is 16384 and the near plane is 0.1, so a fixed NDC bias like 0.002 rejects neighbours up
// to metres away. Distance and bias are both world units here; only the spiral itself is measured
// in pixels.
// `specularOcclusion` (`Material::specularOcclusion`) is the HLSL twin in `pbr_shading.hlsl`.
#include "pbr_shading.hlsl"

[[vk::binding(0, 0)]] Texture2D<float4> sceneColour : register(t0);
[[vk::binding(1, 0)]] Texture2D<float> sceneDepth : register(t1);
[[vk::binding(2, 0)]] Texture2D<float4> sceneNormal : register(t2);
[[vk::binding(3, 0)]] Texture2D<float4> sceneAmbient : register(t3);
[[vk::binding(0, 1)]] SamplerState aoSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer AoConstants : register(b0) {
    column_major float4x4 inverseViewProjection;
    column_major float4x4 viewProjection;
    float4 parameters; // x maximum pixel radius, y strength, z world bias, w sample count
    float4 texelSize;  // x/y one texel, z y-flip, w world-space radius
    float4 variantInfo; // x variant, y directions, z rings per direction, w reserved
};

[[vk::binding(0, 4)]] RWTexture2D<float4> destinationImage : register(u0);

// Unprojects a top-left uv + depth into world space. `inverseViewProjection` is the (un-mirrored)
// canonical view-projection (`Gfx::Camera::canonicalViewProjection`): a backend-mirrored matrix
// would flip the reconstruction on a y-down backend.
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
    // The fullscreen triangle writes canonical (+y up) positions, so on a y-down backend the
    // attribute uv counts up from the bottom. `texelSize.z` is the y-up flag (1 on OpenGL, 0 on
    // Vulkan): when it is clear the attribute is flipped into the top-left uv `worldAt` and the
    // neighbour offsets below assume. `sampleUv` then reads the matching texel.
    const float2 topLeftUv = texelSize.z > 0.5 ? uv0 : float2(uv0.x, 1.0 - uv0.y);
    const float2 sampleUv = texelSize.z > 0.5
        ? float2(topLeftUv.x, 1.0 - topLeftUv.y) : topLeftUv;
    const float centreDepth = sceneDepth.SampleLevel(aoSampler, sampleUv, 0);
    if (centreDepth >= 0.999999) {
        destinationImage[pixel] = float4(sceneColour.SampleLevel(aoSampler, sampleUv, 0).rgb, 1.0); return;
    }
    const float3 centreWorld = worldAt(topLeftUv, centreDepth);
    const float4 normalSample = sceneNormal.SampleLevel(aoSampler, sampleUv, 0);
    const float3 rawNormal = normalSample.rgb * 2.0 - 1.0;
    const float3 centreNormal = dot(rawNormal, rawNormal) > 1e-6
        ? normalize(rawNormal) : float3(0.0, 1.0, 0.0);
    // `normal.a` is the surface roughness (`lambert.frag` writes it): the reflection needs it
    // for `specularOcclusion`, next to the diffuse AO.
    const float roughness = saturate(normalSample.a);
    // The view direction from the reconstructed position towards the eye: the near-plane point
    // on the same ray is `worldAt(topLeftUv, 0.0)` (`inverseViewProjection` unprojects [0, 1]
    // depth, so 0 is the near plane).
    const float3 toEye = worldAt(topLeftUv, 0.0) - centreWorld;
    const float eyeDistance = length(toEye);
    const float3 viewDirection = eyeDistance > 1e-6 ? toEye / eyeDistance
        : float3(0.0, 0.0, 1.0);
    const float nDotV = saturate(dot(centreNormal, viewDirection));

    // A low-discrepancy golden-angle spiral in screen space. The tap radius is derived from the
    // world-space radius below, so columns on a far wall get the same physical contact radius as
    // their bases on the floor instead of a fixed pixel-sized blur.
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
    // Projected size of the world-space radius at the centre depth. `viewProjection[1][1]` carries
    // the vertical focal scale; the vertical resolution turns that into pixels. Clamped to the
    // configured maximum so a sub-pixel gap cannot turn into an unbounded full-screen kernel.
    const float4 centreClip = mul(viewProjection, float4(centreWorld, 1.0));
    const float centreW = max(abs(centreClip.w), 1e-4);
    const float resolutionY = 1.0 / max(texelSize.y, 1e-6);
    const float projectedRadius = worldRadius * 0.5 * resolutionY *
        abs(viewProjection[1][1]) / centreW;
    const float pixelRadius = clamp(projectedRadius, 1.0, max(parameters.x, 1.0));
    float ao = 1.0;
    if (variantInfo.x < 0.5) {
        // The default estimator: the golden-angle spiral (`Material::computeOcclusion`).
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
            // Normal-oriented hemisphere test: an occluder has to sit in front of the tangent plane
            // (the same side as the surface normal). Depth-only AO darkened flat walls and columns
            // where a grazing neighbour was on the wrong side of the plane; the G-buffer normal
            // removes that halo and keeps the contact shadow only where geometry actually covers it.
            const float hemisphere = dot(centreNormal, toNeighbour * invDist);
            if (hemisphere <= 0.0) {
                continue;
            }
            const float falloff = saturate(1.0 - distance * invWorldRadius);
            occlusion += saturate(hemisphere) * falloff;
        }
        ao = saturate(1.0 - parameters.y * occlusion / float(sampleCount));
    } else {
        // The horizon estimator (`SsaoDetail::horizonEstimate`, in world space): `variantInfo.y`
        // directions of `variantInfo.z` rings each, weighted by the selected variant.
        const uint directions = uint(clamp(variantInfo.y, 1.0, 8.0));
        const uint rings = uint(clamp(variantInfo.z, 1.0, 4.0));
        // The clip-space image of the geometric normal has the screen-plane normal in its xy:
        // HBAO weighs each sample axis against that direction.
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
    const float3 colour = sceneColour.SampleLevel(aoSampler, sampleUv, 0).rgb;
    const float4 ambientSample = sceneAmbient.SampleLevel(aoSampler, sampleUv, 0);
    const float3 ambient = ambientSample.rgb;
    // `ambient.a` is the specular share of the indirect term (`lambert.frag`): the two parts
    // are scaled apart below.
    const float specularShare = saturate(ambientSample.a);
    const float3 direct = max(colour - ambient, 0.0);
    // AO scales the indirect diffuse only: sunlit surfaces keep their direct highlight
    // contrast while walls, crevices and recesses under the arches darken properly. The
    // reflection gets specular occlusion instead (5.4, `Material::specularOcclusion`) - less
    // attenuation at grazing angles and for smooth surfaces, where the diffuse AO would
    // over-darken the reflection. At `ao == 1` the specular factor is exactly 1, so an
    // unoccluded pixel is unchanged.
    const float3 diffuse = ambient * (1.0 - specularShare);
    const float3 specular = ambient * specularShare;
    const float specularAO = specularOcclusion(nDotV, ao, roughness);
    destinationImage[pixel] = float4(direct + diffuse * ao + specular * specularAO, 1.0);
}
