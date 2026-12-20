// Bounded screen-space transmission, refraction and dispersion resolve.
//
// The opaque scene (colour + depth) is the refraction source; transmissive surfaces live in a
// separate forward MRT target so they cannot hide the background they refract. Mirrors
// `Material::marchScreenSpaceRefraction` and `Material::compositeTransmission`; no ray tracing.

[[vk::binding(0, 0)]] Texture2D<float4> opaqueColor : register(t0);
[[vk::binding(1, 0)]] Texture2D<float> opaqueDepth : register(t1);
[[vk::binding(2, 0)]] Texture2D<float4> surfaceColor : register(t2);
[[vk::binding(3, 0)]] Texture2D<float> surfaceDepth : register(t3);
[[vk::binding(4, 0)]] Texture2D<float4> surfaceNormal : register(t4);
[[vk::binding(5, 0)]] Texture2D<float4> transmissionData : register(t5);
[[vk::binding(6, 0)]] Texture2D<float4> volumeData : register(t6);
[[vk::binding(0, 1)]] SamplerState resolveSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer TransmissionConstants : register(b0) {
    column_major float4x4 inverseViewProjection;
    column_major float4x4 viewProjection;
    float4 cameraPosition;
    float4 parameters; // x step length, y hit tolerance, z thickness scale, w max steps
    float4 texelSize;  // x/y one texel, z y-flip, w unused
};

[[vk::binding(0, 4)]] RWTexture2D<float4> destinationImage : register(u0);

struct TraceResult {
    float3 colour;
    float travelled;
};

float2 sampleUvOf(float2 topLeftUv) {
    return texelSize.z > 0.5 ? float2(topLeftUv.x, 1.0 - topLeftUv.y) : topLeftUv;
}

// Unprojects a top-left uv + depth into world space. `inverseViewProjection` is the (un-mirrored)
// canonical view-projection (`Gfx::Camera::canonicalViewProjection`): a backend-mirrored matrix
// would flip the reconstruction on a y-down backend.
float3 worldAt(float2 topLeftUv, float depth) {
    const float2 ndc = float2(topLeftUv.x * 2.0 - 1.0, 1.0 - topLeftUv.y * 2.0);
    const float4 clip = float4(ndc, depth, 1.0);
    const float4 world = mul(inverseViewProjection, clip);
    return world.xyz / max(world.w, 1e-6);
}

float2 projectTopLeft(float3 world) {
    const float4 clip = mul(viewProjection, float4(world, 1.0));
    const float w = max(abs(clip.w), 1e-5);
    const float3 ndc = clip.xyz / w;
    return float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
}

float3 refractOrReflect(float3 incident, float3 normal, float ior) {
    const float3 refracted = refract(incident, normal, 1.0 / max(ior, 1.0));
    return dot(refracted, refracted) < 1e-8 ? reflect(incident, normal) : refracted;
}

TraceResult traceRefraction(float2 entryUv, float entryDepth, float3 centreWorld,
                            float3 worldDirection, float thickness) {
    TraceResult result;
    result.colour = opaqueColor.SampleLevel(resolveSampler, sampleUvOf(entryUv), 0).rgb;
    result.travelled = 0.0;
    const float stepLength = max(parameters.x, 1e-4);
    const float2 projectedAtEntry = projectTopLeft(centreWorld);
    const float2 projectedStep = projectTopLeft(centreWorld + worldDirection * stepLength);
    const float2 directionPerUnit = (projectedStep - projectedAtEntry) / stepLength;
    const uint steps = uint(clamp(parameters.w, 1.0, 64.0));
    const float hitTolerance = max(parameters.y, 0.0);
    [loop] for (uint step = 1; step <= steps; ++step) {
        if (step > 1 && stepLength * float(step - 1) >= thickness) {
            break;
        }
        const float distance = min(stepLength * float(step), thickness);
        const float2 sampleTopLeft = entryUv + directionPerUnit * distance;
        if (any(sampleTopLeft < float2(0.0, 0.0)) || any(sampleTopLeft > float2(1.0, 1.0))) {
            break;
        }
        const float depth = opaqueDepth.SampleLevel(resolveSampler, sampleUvOf(sampleTopLeft), 0);
        if (depth < entryDepth) {
            continue;
        }
        if (depth >= 0.999999 || depth > entryDepth + hitTolerance) {
            result.colour = opaqueColor.SampleLevel(resolveSampler,
                sampleUvOf(sampleTopLeft), 0).rgb;
            result.travelled = distance / max(thickness, 1e-4);
            // The *first* background the ray reaches is what is seen through the surface; the
            // loop used to keep overwriting the colour with every later step, so the last and
            // furthest sample won. `thickness` is a scene-unit length: the ABeautifulGame pawn
            // orbs declare 0.22 around a 0.022-wide ball, which projects to more than a fifth of
            // the frame per step - so "the last sample" was the opposite side of the screen and
            // the orb showed an upside-down jumble of the frame instead of what lies behind it.
            break;
        }
    }
    return result;
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const uint2 targetSize = uint2(round(1.0 / max(texelSize.xy, float2(1e-6, 1e-6))));
    if (pixel.x >= targetSize.x || pixel.y >= targetSize.y) {
        return;
    }
    const float2 uv0 = float2((pixel.x + 0.5) * texelSize.x, 1.0 - (pixel.y + 0.5) * texelSize.y);
    // `texelSize.z` is the y-up flag: on a y-down backend the fullscreen triangle's attribute uv
    // counts up from the bottom, so it is flipped into the top-left uv `worldAt` and `sampleUvOf`
    // expect; the texel read flips the other way round inside `sampleUvOf`.
    const float2 entryUv = texelSize.z > 0.5 ? uv0 : float2(uv0.x, 1.0 - uv0.y);
    const float2 entrySampleUv = sampleUvOf(entryUv);
    const float4 opaqueAtEntry = opaqueColor.SampleLevel(resolveSampler, entrySampleUv, 0);
    const float entrySurfaceDepth = surfaceDepth.SampleLevel(resolveSampler, entrySampleUv, 0);
    if (entrySurfaceDepth >= 0.999999) {
        destinationImage[pixel] = float4(opaqueAtEntry.rgb, 1.0); return;
    }
    const float opaqueDepthEntry = opaqueDepth.SampleLevel(resolveSampler, entrySampleUv, 0);
    if (opaqueDepthEntry < entrySurfaceDepth) {
        // An opaque surface is in front of this transmissive fragment.
        destinationImage[pixel] = float4(opaqueAtEntry.rgb, 1.0); return;
    }
    const float4 reflected = surfaceColor.SampleLevel(resolveSampler, entrySampleUv, 0);
    const float4 transmissionInfo = transmissionData.SampleLevel(resolveSampler, entrySampleUv, 0);
    const float transmission = saturate(transmissionInfo.r);
    if (transmission <= 0.001) {
        destinationImage[pixel] = float4(reflected.rgb, 1.0); return;
    }

    const float3 centreWorld = worldAt(entryUv, entrySurfaceDepth);
    const float3 incident = normalize(centreWorld - cameraPosition.xyz);
    const float3 rawNormal =
        surfaceNormal.SampleLevel(resolveSampler, entrySampleUv, 0).rgb * 2.0 - 1.0;
    float3 normal = dot(rawNormal, rawNormal) > 1e-6
        ? normalize(rawNormal) : float3(0.0, 1.0, 0.0);
    if (dot(normal, incident) > 0.0) {
        normal = -normal;
    }

    const float ior = max(transmissionInfo.g, 1.0);
    const float dispersion = max(transmissionInfo.a, 0.0);
    const float materialThickness = max(transmissionInfo.b * max(parameters.z, 0.0), 0.0);
    const float traceThickness = max(materialThickness, 0.05);
    const float3 centralDirection = refractOrReflect(incident, normal, ior);
    TraceResult trace = traceRefraction(entryUv, entrySurfaceDepth, centreWorld,
        centralDirection, traceThickness);
    float3 refracted = trace.colour;
    if (dispersion > 1e-6) {
        const float abbe = 20.0 / dispersion;
        const float spread = (ior - 1.0) / max(abbe, 1.0);
        const float3 channelIor = float3(ior - 0.5 * spread, ior, ior + 0.5 * spread);
        const TraceResult red = traceRefraction(entryUv, entrySurfaceDepth, centreWorld,
            refractOrReflect(incident, normal, channelIor.x), traceThickness);
        const TraceResult blue = traceRefraction(entryUv, entrySurfaceDepth, centreWorld,
            refractOrReflect(incident, normal, channelIor.z), traceThickness);
        refracted = float3(red.colour.r, trace.colour.g, blue.colour.b);
    }

    const float4 volumeInfo = volumeData.SampleLevel(resolveSampler, entrySampleUv, 0);
    float3 transmittance = float3(1.0, 1.0, 1.0);
    const float attenuationDistance = volumeInfo.a;
    if (materialThickness > 0.0 && attenuationDistance > 0.0 && attenuationDistance < 1e30) {
        const float ratio = materialThickness / attenuationDistance;
        const float3 attenuationColour = saturate(volumeInfo.rgb);
        transmittance = pow(attenuationColour, float3(ratio, ratio, ratio));
    }
    const float3 resolved = reflected.rgb + transmission * refracted * transmittance;
    destinationImage[pixel] = float4(resolved, 1.0);
}
