// Full per-layer icon painter, mirroring `paintField` including per-layer shadow, glow,
// extrusion, outline, patterns, material fills, lighting and blending. Writes into a
// ping-pong premultiplied composite buffer.
#include "icon_gpu_common.hlsl"

[[vk::binding(0, 3)]] StructuredBuffer<float2> field : register(t0);
[[vk::binding(1, 3)]] StructuredBuffer<float> deep : register(t1);
[[vk::binding(2, 3)]] StructuredBuffer<float> normals : register(t2);
[[vk::binding(3, 3)]] StructuredBuffer<float4> materialSamples : register(t3);
[[vk::binding(4, 3)]] StructuredBuffer<float4> compositeIn : register(t4);
[[vk::binding(5, 3)]] RWStructuredBuffer<float4> compositeOut : register(u5);
[[vk::binding(6, 3)]] StructuredBuffer<IconLayerPaintParams> settings : register(t6);
[[vk::binding(7, 3)]] StructuredBuffer<float4> context : register(t7);

float2 fieldAt(int x, int y, int width, int height) {
    const int cx = clamp(x, 0, width - 1);
    const int cy = clamp(y, 0, height - 1);
    return field[uint(cy) * uint(width) + uint(cx)];
}

float normalsAt(int x, int y, int width, int height) {
    const int cx = clamp(x, 0, width - 1);
    const int cy = clamp(y, 0, height - 1);
    return normals[uint(cy) * uint(width) + uint(cx)];
}

float2 fieldBilinear(float2 pixel) {
    const int width = int(settings[0].canvas.x);
    const int height = int(settings[0].canvas.y);
    const float localX = pixel.x - 0.5;
    const float localY = pixel.y - 0.5;
    const int x0 = int(floor(localX));
    const int y0 = int(floor(localY));
    const float tx = localX - float(x0);
    const float ty = localY - float(y0);
    const float2 v00 = fieldAt(x0, y0, width, height);
    const float2 v10 = fieldAt(x0 + 1, y0, width, height);
    const float2 v01 = fieldAt(x0, y0 + 1, width, height);
    const float2 v11 = fieldAt(x0 + 1, y0 + 1, width, height);
    return lerp(lerp(v00, v10, tx), lerp(v01, v11, tx), ty);
}

float materialMicroAt(int x, int y, IconLayerPaintParams params, int left, int top, int right,
                      int bottom) {
    const int cx = clamp(x, left, max(left, right));
    const int cy = clamp(y, top, max(top, bottom));
    const uint index = uint(cy * int(params.canvas.x) + cx);
    return materialSamples[index * 2u].a;
}

void overPixel(inout float4 destination, float3 colour, float amount) {
    if (amount <= 0.0) return;
    const float keep = 1.0 - amount;
    destination.x = colour.x * amount + destination.x * keep;
    destination.y = colour.y * amount + destination.y * keep;
    destination.z = colour.z * amount + destination.z * keep;
    destination.w = amount + destination.w * keep;
}

void addPixel(inout float4 destination, float3 colour, float amount) {
    if (amount <= 0.0) return;
    destination.x += colour.x * amount;
    destination.y += colour.y * amount;
    destination.z += colour.z * amount;
    destination.w = iconClamp01(destination.w + amount * 0.5);
}

void screenPixel(inout float4 destination, float3 colour, float amount) {
    if (amount <= 0.0) return;
    const float3 sourceColour = clamp(colour * amount, 0.0, 1.0);
    destination.x = 1.0 - (1.0 - iconClamp01(destination.x)) * (1.0 - sourceColour.x);
    destination.y = 1.0 - (1.0 - iconClamp01(destination.y)) * (1.0 - sourceColour.y);
    destination.z = 1.0 - (1.0 - iconClamp01(destination.z)) * (1.0 - sourceColour.z);
    destination.w = iconClamp01(destination.w + amount * (1.0 - destination.w));
}

float patternMask(IconLayerPaintParams params, uint x, uint y, float depth, float4 bounds,
                  float maxDepth) {
    const int lines = max(1, int(params.params1.w));
    const float width = max(1.0, 0.012 * max(bounds.z - bounds.x, bounds.w - bounds.y));
    const float centreX = 0.5 * (bounds.x + bounds.z);
    const float centreY = 0.5 * (bounds.y + bounds.w);
    const float localX = float(x) + 0.5 - centreX;
    const float localY = float(y) + 0.5 - centreY;
    const uint pattern = uint(params.pattern.w);
    float mask = 0.0;
    if ((pattern & 1u) != 0u) {
        for (int lineIndex = 0; lineIndex < lines; ++lineIndex) {
            const float level = maxDepth * float(lineIndex + 1) / float(lines + 1);
            const float falloff = 1.0 - iconSmoothStep(width * 0.5, width * 0.5 + 0.9,
                abs(depth - level));
            mask = max(mask, falloff);
        }
    }
    if ((pattern & 2u) != 0u) {
        const float diagonal = abs(abs(localX) - abs(localY)) * 0.70710678;
        mask = max(mask, 1.0 - iconSmoothStep(width * 0.5, width * 0.5 + 0.9, diagonal));
    }
    if ((pattern & 4u) != 0u) {
        const float step = 6.2831853 / (float(lines) * 4.0);
        const float radius = length(float2(localX, localY));
        const float angle = atan2(localY, localX);
        const float lateral = abs(iconRemainder(angle, step));
        const float distanceToSpoke = radius * sin(lateral);
        const float ring = iconSmoothStep(maxDepth * 0.22, maxDepth * 0.22 + 2.0, radius)
            * (1.0 - iconSmoothStep(maxDepth * 0.78, maxDepth * 0.88, radius));
        mask = max(mask, (1.0 - iconSmoothStep(width * 0.5, width * 0.5 + 0.9,
            distanceToSpoke)) * ring);
    }
    return iconClamp01(mask);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const IconLayerPaintParams params = settings[0];
    const uint width = params.canvas.x;
    const uint height = params.canvas.y;
    if (id.x >= width || id.y >= height) return;
    const uint index = id.y * width + id.x;
    float4 result = compositeIn[index];
    const float4 bounds = context[0];
    const float maxDepth = context[1].x;
    const int left = int(bounds.x);
    const int top = int(bounds.y);
    const int right = int(bounds.z);
    const int bottom = int(bounds.w);
    if (int(id.x) < left || int(id.x) >= right || int(id.y) < top || int(id.y) >= bottom) {
        compositeOut[index] = result;
        return;
    }
    const float2 current = fieldAt(int(id.x), int(id.y), int(width), int(height));
    const float distance = current.x;
    const float smooth = current.y;
    const float opacity = iconClamp01(params.glowParams.w);
    const float fillMode = params.hi.w;
    const float blendMode = params.lo.w;
    const float outlineWidth = params.edge.w;
    const float outlineCoverage = iconClamp01(distance + outlineWidth + 0.5);
    const float fillCoverage = iconClamp01(distance + 0.5);

    if (params.shadow.w > 0.0) {
        const float sampled = fieldBilinear(float2(float(id.x) + 0.5 - params.shadowParams.x,
            float(id.y) + 0.5 - params.shadowParams.y)).y;
        const float soft = max(params.shadowParams.z, 0.75);
        const float amount = iconSmoothStep(-soft, soft, sampled) * params.shadow.w * opacity;
        overPixel(result, params.shadow.rgb, amount);
    }
    if (params.glow.w > 0.0 && params.glowParams.x > 0.0) {
        const float outside = iconClamp01(-smooth / params.glow.w);
        const float amount = pow(1.0 - outside, max(params.glowParams.y, 0.1))
            * params.glowParams.x * (1.0 - fillCoverage) * opacity;
        addPixel(result, params.glow.rgb, amount);
    }
    if (params.glowParams.z > 0.0) {
        const float back = fieldBilinear(float2(
            float(id.x) + 0.5 - params.params3.z * params.glowParams.z,
            float(id.y) + 0.5 - params.params3.w * params.glowParams.z)).y;
        const float side = iconClamp01(back + 0.5) * (1.0 - fillCoverage) * opacity;
        overPixel(result, params.extrusion.rgb, side);
    }
    if (outlineCoverage > 0.0) {
        overPixel(result, params.edge.rgb, outlineCoverage * opacity);
    }
    if (fillCoverage > 0.0) {
        const float3 white = float3(1.0, 1.0, 1.0);
        const float3 black = float3(0.0, 0.0, 0.0);
        const float rampTop = bounds.y;
        const float rampHeight = bounds.w - bounds.y;
        const float ramp = rampHeight > 0.0
            ? iconClamp01((float(id.y) + 0.5 - rampTop) / rampHeight) : 0.5;
        const float depth = max(deep[index], 0.0);
        const float2 gradient = float2(
            (normalsAt(int(id.x) + 1, int(id.y), int(width), int(height))
             - normalsAt(int(id.x) - 1, int(id.y), int(width), int(height))) * 0.5,
            (normalsAt(int(id.x), int(id.y) + 1, int(width), int(height))
             - normalsAt(int(id.x), int(id.y) - 1, int(width), int(height))) * 0.5);
        float3 normal = float3(-gradient.x, -gradient.y, 1.0);
        const bool materialFill = params.flags.x != 0u;
        const float4 materialAlbedoMicro = materialFill
            ? materialSamples[index * 2u] : float4(0.0, 0.0, 0.0, 0.0);
        const float4 materialSurface = materialFill
            ? materialSamples[index * 2u + 1u] : float4(0.0, 0.0, 0.0, 0.0);
        if (materialFill) {
            const int maxX = max(left, right - 1);
            const int maxY = max(top, bottom - 1);
            const float slopeX = (materialMicroAt(int(id.x) + 1, int(id.y), params, left, top,
                maxX, maxY) - materialMicroAt(int(id.x) - 1, int(id.y), params, left, top,
                maxX, maxY)) * 0.5;
            const float slopeY = (materialMicroAt(int(id.x), int(id.y) + 1, params, left, top,
                maxX, maxY) - materialMicroAt(int(id.x), int(id.y) - 1, params, left, top,
                maxX, maxY)) * 0.5;
            normal += float3(-slopeX, -slopeY, 0.0) * 2.0;
        }
        normal = normalize(normal);
        const float lit = dot(normal, params.light.xyz);
        float3 colour = float3(0.0, 0.0, 0.0);
        if (fillMode < 0.5) {
            colour = params.hi.rgb;
        } else if (fillMode < 1.5) {
            colour = iconLerp3(params.hi.rgb, params.lo.rgb, ramp);
        } else if (fillMode < 2.5) {
            const float2 centre = float2(0.5 * (bounds.x + bounds.z), 0.5 * (bounds.y + bounds.w));
            const float radius = length(float2(float(id.x) + 0.5 - centre.x,
                float(id.y) + 0.5 - centre.y));
            const float radialRadius = max(1.0, 0.5 * max(bounds.z - bounds.x,
                bounds.w - bounds.y));
            colour = iconLerp3(params.hi.rgb, params.lo.rgb,
                iconClamp01(radius / radialRadius));
        } else if (fillMode < 3.5) {
            const float fromEdge = iconClamp01(smooth / max(params.shadowParams.w, 0.01));
            const float slope = (1.0 - fromEdge) * 2.4;
            const float3 metal = normalize(float3(-gradient.x * slope, -gradient.y * slope, 1.0));
            const float nDotL = dot(metal, params.light.xyz);
            const float nDotH = max(0.0, dot(metal, params.halfVector.xyz));
            const float specular = pow(nDotH, 18.0) * params.halfVector.w;
            const float tone = iconClamp01(0.52 + 0.48 * nDotL - 0.12 * ramp);
            const float3 base = tone > 0.5
                ? iconLerp3(params.lo.rgb, params.hi.rgb, (tone - 0.5) * 2.0)
                : iconLerp3(params.shadow.rgb, params.lo.rgb, tone * 2.0);
            const float occlusion = iconLerp(0.68, 1.0,
                iconSmoothStep(0.0, params.shadowParams.w * 0.35, max(smooth, 0.0)));
            colour = base * occlusion + float3(specular, specular, specular);
        } else if (fillMode < 4.5) {
            const float core = iconSmoothStep(0.0, max(maxDepth * 0.6, 1.0), depth);
            colour = iconLerp3(params.lo.rgb, params.hi.rgb, core) * (1.0 + 0.45 * core);
        } else if (materialFill) {
            colour = materialAlbedoMicro.rgb * params.materialTint.rgb;
        } else {
            colour = params.hi.rgb;
        }
        colour *= 1.0 + params.params3.y * (0.5 - ramp);
        if (params.flags.y != 0u && uint(params.pattern.w) != 0u) {
            colour = iconLerp3(colour, params.pattern.rgb,
                patternMask(params, id.x, id.y, depth, bounds, maxDepth) * 0.85);
        }
        const float band = 1.0 - iconSmoothStep(0.0, max(params.shadowParams.w, 0.01),
            max(smooth, 0.0));
        const float shade = lit * band * params.extrusion.w;
        if (shade > 0.0) {
            colour = iconLerp3(colour, white, iconClamp01(shade));
        } else if (shade < 0.0) {
            colour = iconLerp3(colour, black, iconClamp01(-shade) * 0.85);
        }
        const float metalness = materialFill ? max(params.params3.x, materialSurface.x)
            : params.params3.x;
        const float shine = materialFill ? materialSurface.y : 0.0;
        const float glossExponent = materialFill
            ? iconLerp(params.light.w, materialSurface.z, 0.5) : params.light.w;
        if (metalness > 0.0) {
            colour = iconLerp3(colour, colour * (0.55 + 0.9 * iconClamp01(lit)), metalness);
        }
        const float specularAmount = materialFill
            ? params.halfVector.w * (0.45 + 0.9 * shine) : params.halfVector.w;
        if (specularAmount > 0.0) {
            const float specular = pow(max(0.0, dot(normal, params.halfVector.xyz)),
                glossExponent) * specularAmount * (0.35 + 0.65 * band);
            colour += float3(specular, specular, specular);
        }
        if (params.rim.w > 0.0) {
            float rim = 1.0 - iconSmoothStep(params.rim.w, params.rim.w + 1.0, max(smooth, 0.0));
            rim *= 0.30 + 0.70 * iconClamp01(0.5 + 0.6 * lit);
            colour = iconLerp3(colour, params.rim.rgb, rim * 0.9);
        }
        if (params.params1.z > 0.0 && params.innerGlow.w > 0.0) {
            const float inner = 1.0 - iconClamp01(max(smooth, 0.0) / params.params1.z);
            colour += params.innerGlow.rgb * (inner * inner * params.innerGlow.w);
        }
        if (params.materialTint.w > 0.0) {
            const float gloss = params.materialTint.w
                * (1.0 - iconSmoothStep(0.10, 0.52, ramp))
                * iconSmoothStep(params.rim.w * 0.5, params.rim.w + 2.5, max(smooth, 0.0));
            colour = iconLerp3(colour, white, iconClamp01(gloss) * 0.55);
        }
        colour = max(colour, float3(0.0, 0.0, 0.0));
        const float coverage = fillCoverage * opacity;
        if (blendMode < 0.5) overPixel(result, colour, coverage);
        else if (blendMode < 1.5) addPixel(result, colour, coverage);
        else screenPixel(result, colour, coverage);
    }
    compositeOut[index] = result;
}
