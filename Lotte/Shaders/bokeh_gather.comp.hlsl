// Near or far bokeh gather, the GPU twin of the gather half of `bokehGatherPixel`.
//
// `fieldAndDepth.x` selects the ramp (0 near, 1 far). Samples follow the deterministic aperture
// kernel, are rejected by the spillage rule (a smaller CoC at a nearer depth), and are weighted by
// `pow(luminance, karis.x) + karis.y` so a bright specular does not dominate its neighbours.
[[vk::binding(0, 0)]] Texture2D<float4> sceneColour : register(t0);
[[vk::binding(1, 0)]] Texture2D<float> sceneDepth : register(t1);
[[vk::binding(2, 0)]] Texture2D<float4> cocTexture : register(t2);
[[vk::binding(0, 1)]] SamplerState bokehSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer BokehConstants : register(b0) {
    float4 lens;          // x focusDistance, y focusRange, z aperture, w focalLength
    float4 cocLimits;     // x maxCoC, y maxSamples, z shape, w rotationDegrees
    float4 karis;         // x exponent, y bias, z nearField, w farField
    float4 fill;          // x fillRadius, y blurRadius, z mode, w direction
    float4 fieldAndDepth; // x field, y nearPlane, z farPlane, w skyAtInfinity
    float4 targetRect;    // x/y one destination texel, z/w destination size
};

[[vk::binding(0, 4)]] RWTexture2D<float4> destinationImage : register(u0);

float linearDepth(float windowDepth) {
    const float nearPlane = max(fieldAndDepth.y, 1e-4);
    const float farPlane = max(fieldAndDepth.z, nearPlane + 1e-4);
    return nearPlane * farPlane / max(farPlane - windowDepth * (farPlane - nearPlane), 1e-4);
}

float polygonScale(float angle, float rotation, uint lines) {
    const float period = 3.141592653589793 / float(lines);
    float local = angle - rotation;
    local -= period * floor(local / period);
    return cos(3.141592653589793 / (2.0 * float(lines)))
        / max(cos(local - period * 0.5), 1e-3);
}

// Mirrors `bokehKernelOffsets`: index `i` of `count` (the even, symmetric prefix).
float2 bokehOffset(uint index, uint count) {
    const uint pairs = max(count / 2, 1);
    const uint pairIndex = index / 2;
    const float side = (index % 2 == 0) ? 1.0 : -1.0;
    const float rotation = radians(cocLimits.w);
    const int shape = int(cocLimits.z + 0.5);
    if (shape == 0) {
        const float angle = rotation + float(pairIndex) * 2.39996323;
        const float radius = sqrt((float(pairIndex) + 0.5) / float(pairs));
        return float2(cos(angle), sin(angle)) * radius * side;
    }
    uint lines = 4;
    float baseRotation = rotation;
    if (shape == 1) {
        lines = 2;
    } else if (shape == 2) {
        lines = 2;
        baseRotation += radians(45.0);
    } else if (shape == 3) {
        lines = 3;
    } else if (shape == 5) {
        lines = 4;
    }
    const uint lineIndex = pairIndex % lines;
    const uint level = pairIndex / lines;
    const uint levels = (pairs + lines - 1) / lines;
    const float t = float(level + 1) / float(levels);
    const float lineAngle =
        baseRotation + float(lineIndex) * (3.141592653589793 / float(lines));
    float scale = 1.0;
    if (shape == 3 || shape == 4) {
        const float angle = rotation + float(lineIndex) * (3.141592653589793 / float(lines));
        scale = polygonScale(angle, rotation, lines);
    } else if (shape == 5) {
        scale = (lineIndex % 2 == 1) ? 0.55 : 1.0;
    }
    return float2(cos(lineAngle), sin(lineAngle)) * (t * scale) * side;
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const uint2 targetSize = uint2(targetRect.z + 0.5, targetRect.w + 0.5);
    if (pixel.x >= targetSize.x || pixel.y >= targetSize.y) {
        return;
    }
    const float2 uv = (float2(pixel) + 0.5) * targetRect.xy;
    const float3 centre = sceneColour.SampleLevel(bokehSampler, uv, 0).rgb;
    const float windowDepth = sceneDepth.SampleLevel(bokehSampler, uv, 0);
    const float centreDepth = linearDepth(windowDepth);
    const float4 centreCoc = cocTexture.SampleLevel(bokehSampler, uv, 0);
    const bool farField = fieldAndDepth.x > 0.5;
    const float baseWeight = farField ? centreCoc.g : centreCoc.r;
    const float basePixels = baseWeight * max(cocLimits.x, 0.0);
    if (basePixels <= 1e-4) {
        destinationImage[pixel] = float4(centre, 1.0);
        return;
    }
    const uint count = (uint)clamp(cocLimits.y, 1.0, 64.0);
    const uint effective = count < 2 ? 1 : (count / 2) * 2;
    const float centreLuma = max(dot(max(centre, float3(0.0, 0.0, 0.0)),
        float3(0.2126, 0.7152, 0.0722)), 0.0);
    const float centreWeight =
        max(pow(centreLuma, max(karis.x, 0.0)) + max(karis.y, 0.0), 1e-5);
    float3 sum = centre * centreWeight;
    float weightSum = centreWeight;
    for (uint i = 0; i < effective; ++i) {
        const float2 offset = count < 2 ? float2(0.0, 0.0) : bokehOffset(i, count);
        const float2 sampleUv = clamp(uv + offset * basePixels * targetRect.xy,
            float2(0.0, 0.0), float2(1.0, 1.0));
        const float3 sampleColour = sceneColour.SampleLevel(bokehSampler, sampleUv, 0).rgb;
        const float sampleDepth =
            linearDepth(sceneDepth.SampleLevel(bokehSampler, sampleUv, 0));
        const float4 sampleCoc = cocTexture.SampleLevel(bokehSampler, sampleUv, 0);
        const float sampleWeight = farField ? sampleCoc.g : sampleCoc.r;
        // Spillage rule: a smaller CoC at a nearer depth must not leak into a blurred surface.
        if (sampleWeight < baseWeight && sampleDepth < centreDepth) {
            continue;
        }
        const float luma = max(dot(max(sampleColour, float3(0.0, 0.0, 0.0)),
            float3(0.2126, 0.7152, 0.0722)), 0.0);
        const float weight =
            max(pow(luma, max(karis.x, 0.0)) + max(karis.y, 0.0), 1e-5);
        sum += sampleColour * weight;
        weightSum += weight;
    }
    destinationImage[pixel] = float4(weightSum > 1e-5 ? sum / weightSum : centre, 1.0);
}
