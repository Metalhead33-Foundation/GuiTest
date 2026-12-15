// Per-pixel icon face painter: the bounded core of `paintField` (outline, fill, bevel, rim,
// specular, gloss and the three blend modes). Whole-stack composition, glow/shadow blur,
// extrusion and material-fill sampling remain caller-side.
#include "icon_gpu_common.hlsl"

[[vk::binding(0, 3)]] StructuredBuffer<float2> field : register(t0);
[[vk::binding(1, 3)]] StructuredBuffer<IconPaintParams> settings : register(t1);
[[vk::binding(2, 3)]] RWStructuredBuffer<float4> outputPixels : register(u2);

float2 fieldAt(int x, int y, int width, int height) {
    const int cx = clamp(x, 0, width - 1);
    const int cy = clamp(y, 0, height - 1);
    return field[uint(cy) * uint(width) + uint(cx)];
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
    const float3 source = clamp(colour * amount, 0.0, 1.0);
    destination.x = 1.0 - (1.0 - iconClamp01(destination.x)) * (1.0 - source.x);
    destination.y = 1.0 - (1.0 - iconClamp01(destination.y)) * (1.0 - source.y);
    destination.z = 1.0 - (1.0 - iconClamp01(destination.z)) * (1.0 - source.z);
    destination.w = iconClamp01(destination.w + amount * (1.0 - destination.w));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const IconPaintParams params = settings[0];
    const uint width = params.canvas.x;
    const uint height = params.canvas.y;
    if (id.x >= width || id.y >= height) {
        return;
    }
    float4 result = float4(0.0, 0.0, 0.0, 0.0);
    if (id.x < params.region.x || id.x >= params.region.z
        || id.y < params.region.y || id.y >= params.region.w) {
        outputPixels[id.y * width + id.x] = result;
        return;
    }
    const float2 current = fieldAt(int(id.x), int(id.y), int(width), int(height));
    const float distance = current.x;
    const float smooth = current.y;
    const float opacity = iconClamp01(params.params0.x);
    const float fillMode = params.hi.w;
    const float blendMode = params.lo.w;
    const float outlineWidth = params.edge.w;
    const float outlineCoverage = iconClamp01(distance + outlineWidth + 0.5);
    const float fillCoverage = iconClamp01(distance + 0.5);
    if (outlineCoverage > 0.0) {
        overPixel(result, params.edge.rgb, outlineCoverage * opacity);
    }
    if (fillCoverage > 0.0) {
        const float3 white = float3(1.0, 1.0, 1.0);
        const float3 black = float3(0.0, 0.0, 0.0);
        const float rampHeight = params.params2.y;
        const float ramp = rampHeight > 0.0
            ? iconClamp01((float(id.y) + 0.5 - params.params2.x) / rampHeight) : 0.5;
        const float depth = max(params.params1.x, 0.0);
        const float2 gradient = float2(
            (fieldAt(int(id.x) + 1, int(id.y), int(width), int(height)).y
             - fieldAt(int(id.x) - 1, int(id.y), int(width), int(height)).y) * 0.5,
            (fieldAt(int(id.x), int(id.y) + 1, int(width), int(height)).y
             - fieldAt(int(id.x), int(id.y) - 1, int(width), int(height)).y) * 0.5);
        const float3 normal = normalize(float3(-gradient.x, -gradient.y, 1.0));
        const float lit = dot(normal, params.light.xyz);
        float3 colour = float3(0.0, 0.0, 0.0);
        if (fillMode < 0.5) {
            colour = params.hi.rgb;
        } else if (fillMode < 1.5) {
            colour = iconLerp3(params.hi.rgb, params.lo.rgb, ramp);
        } else if (fillMode < 2.5) {
            const float radius = length(float2(float(id.x) + 0.5 - params.params1.y,
                float(id.y) + 0.5 - params.params1.z));
            colour = iconLerp3(params.hi.rgb, params.lo.rgb,
                iconClamp01(radius / max(params.params1.w, 1.0)));
        } else if (fillMode < 3.5) {
            const float fromEdge = iconClamp01(smooth / max(params.shadow.w, 0.01));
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
                iconSmoothStep(0.0, params.shadow.w * 0.35, max(smooth, 0.0)));
            colour = base * occlusion + float3(specular, specular, specular);
        } else if (fillMode < 4.5) {
            const float core = iconSmoothStep(0.0, max(params.params1.x * 0.6, 1.0), depth);
            colour = iconLerp3(params.lo.rgb, params.hi.rgb, core) * (1.0 + 0.45 * core);
        } else {
            colour = params.hi.rgb;
        }
        colour *= 1.0 + params.params0.w * (0.5 - ramp);
        const float band = 1.0 - iconSmoothStep(0.0, max(params.shadow.w, 0.01),
            max(smooth, 0.0));
        const float shade = lit * band * params.light.w;
        if (shade > 0.0) {
            colour = iconLerp3(colour, white, iconClamp01(shade));
        } else if (shade < 0.0) {
            colour = iconLerp3(colour, black, iconClamp01(-shade) * 0.85);
        }
        const float metalness = params.params0.z;
        if (metalness > 0.0) {
            colour = iconLerp3(colour, colour * (0.55 + 0.9 * iconClamp01(lit)), metalness);
        }
        if (params.halfVector.w > 0.0) {
            const float specular = pow(max(0.0, dot(normal, params.halfVector.xyz)),
                params.params0.y) * params.halfVector.w * (0.35 + 0.65 * band);
            colour += float3(specular, specular, specular);
        }
        if (params.rim.w > 0.0) {
            float rim = 1.0 - iconSmoothStep(params.rim.w, params.rim.w + 1.0, max(smooth, 0.0));
            rim *= 0.30 + 0.70 * iconClamp01(0.5 + 0.6 * lit);
            colour = iconLerp3(colour, params.rim.rgb, rim * 0.9);
        }
        if (params.params2.z > 0.0 && params.innerGlow.w > 0.0) {
            const float inner = 1.0 - iconClamp01(max(smooth, 0.0) / params.params2.z);
            colour += params.innerGlow.rgb * (inner * inner * params.innerGlow.w);
        }
        if (params.materialTint.w > 0.0) {
            const float gloss = params.materialTint.w * (1.0 - iconSmoothStep(0.10, 0.52, ramp))
                * iconSmoothStep(params.rim.w * 0.5, params.rim.w + 2.5, max(smooth, 0.0));
            colour = iconLerp3(colour, white, iconClamp01(gloss) * 0.55);
        }
        colour = max(colour, float3(0.0, 0.0, 0.0));
        const float coverage = fillCoverage * opacity;
        if (blendMode < 0.5) {
            overPixel(result, colour, coverage);
        } else if (blendMode < 1.5) {
            addPixel(result, colour, coverage);
        } else {
            screenPixel(result, colour, coverage);
        }
    }
    outputPixels[id.y * width + id.x] = result;
}
