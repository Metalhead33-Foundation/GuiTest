// Evaluates the built-in LteGuiMaterials icon recipes per pixel (GPU material fill).
#include "icon_gpu_common.hlsl"
#include "procedural_noise.hlsl"

[[vk::binding(0, 3)]] StructuredBuffer<float2> field : register(t0);
[[vk::binding(1, 3)]] StructuredBuffer<float> cracks : register(t1);
[[vk::binding(2, 3)]] StructuredBuffer<IconMaterialParams> settings : register(t2);
[[vk::binding(3, 3)]] RWStructuredBuffer<float4> outputSamples : register(u3);

float sampleCrack(IconMaterialParams params, float2 position, int size) {
    if (size <= 0) return 0.0;
    const float x = clamp(position.x, 0.0, float(size));
    const float y = clamp(position.y, 0.0, float(size));
    const float localX = x - 0.5;
    const float localY = y - 0.5;
    const int x0 = int(floor(localX));
    const int y0 = int(floor(localY));
    const float tx = localX - float(x0);
    const float ty = localY - float(y0);
    const uint base = params.meta.z;
    const int ax0 = clamp(x0, 0, size - 1);
    const int ay0 = clamp(y0, 0, size - 1);
    const int ax1 = clamp(x0 + 1, 0, size - 1);
    const int ay1 = clamp(y0 + 1, 0, size - 1);
    const float v00 = cracks[base + uint(ay0 * size + ax0)];
    const float v10 = cracks[base + uint(ay0 * size + ax1)];
    const float v01 = cracks[base + uint(ay1 * size + ax0)];
    const float v11 = cracks[base + uint(ay1 * size + ax1)];
    return lerp(lerp(v00, v10, tx), lerp(v01, v11, tx), ty);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const IconMaterialParams params = settings[0];
    const uint packedSize = params.meta.w;
    const int crackSize = int(packedSize & 0xFFFFu);
    const uint side = packedSize >> 16;
    if (id.x >= side || id.y >= side) return;
    const uint index = id.y * side + id.x;
    const float2 position = float2(float(id.x) + 0.5, float(id.y) + 0.5) * params.params2.x;
    const float distance = -field[index].x;
    const uint kind = params.meta.x;
    const uint seed = params.meta.y;
    float3 albedo = float3(1.0, 1.0, 1.0);
    float micro = 0.0;
    float metal = 0.0;
    float shine = 0.0;
    float gloss = 20.0;
    if (kind == 1u || kind == 2u) {
        const float angle = params.params0.x;
        const float cosine = cos(angle);
        const float sine = sin(angle);
        const float u = position.x * cosine + position.y * sine;
        const float v = -position.x * sine + position.y * cosine;
        const float scale = params.params1.y;
        const float streak = params.params0.y;
        const float crackStrength = params.params0.z;
        const float wear = params.params0.w;
        const float wearWidth = params.params1.x;
        const float microAmplitude = params.params1.z;
        const float coarse = procFbm(position * (0.018 * scale), seed, 4u);
        const float strokes = procFbm(float2(u * 0.030 * scale, v * 0.30 * scale), seed + 17u, 4u);
        const float fineStrokes = procFbm(float2(u * 0.085 * scale, v * 0.65 * scale), seed + 31u, 3u);
        const float zone = procSmoothStep(0.52, 0.74, procFbm(position * 0.040, seed + 233u, 3u));
        float crack = 0.0;
        if (crackSize > 0) {
            crack = (1.0 - procSmoothStep(0.0, 0.055, sampleCrack(params, position, crackSize))) * zone;
        } else {
            const float ridge = abs(procFbm(position * 0.05, seed + 5u, 3u) - 0.5) * 2.0;
            crack = (1.0 - procSmoothStep(0.0, 0.30, ridge)) * zone;
        }
        const float pits = procSmoothStep(0.66, 0.82, procFbm(position * 0.11, seed + 77u, 3u));
        const float grain = procLatticeGradient2D(position.x * 0.45, position.y * 0.45, seed + 9u);
        float tone = 0.28 * coarse + 0.44 * strokes * streak + 0.17 * fineStrokes + 0.11 * grain;
        const float bias = 0.5 * (0.28 + 0.44 * streak + 0.28);
        tone = iconClamp01((tone - bias) * 2.8 + 0.5);
        float3 colour = tone < 0.5
            ? lerp(params.colour0.rgb, params.colour1.rgb, tone * 2.0)
            : lerp(params.colour1.rgb, params.colour2.rgb, (tone - 0.5) * 2.0);
        colour *= (1.0 - crackStrength * 0.62 * crack) * (1.0 - 0.22 * pits);
        const float wearNoise = procFbm(position * 0.24, seed + 55u, 3u);
        const float wearMask = (1.0 - procSmoothStep(0.0, wearWidth, -distance))
            * procSmoothStep(0.30, 0.60, wearNoise + 0.3 * (1.0 - procSmoothStep(0.0, 1.6, -distance)));
        colour = lerp(colour, params.colour3.rgb, iconClamp01(wearMask * wear));
        albedo = colour;
        micro = (0.50 * strokes + 0.25 * fineStrokes + 0.25 * grain - 0.5)
            - 0.7 * crackStrength * crack - 0.25 * pits;
        micro *= microAmplitude;
        gloss = 20.0;
    } else if (kind == 3u) {
        const float noise = procFbm(position * 0.2, seed, 3u);
        const float brightness = params.params1.w;
        albedo = lerp(params.colour0.rgb, params.colour1.rgb,
            iconClamp01(0.30 + noise * 0.85)) * brightness;
        micro = noise * 0.12;
        metal = 1.0;
        gloss = 26.0;
    } else if (kind == 4u) {
        const float depth = params.params2.y;
        const float t = depth > 0.0 ? iconClamp01(-distance / depth) : 1.0;
        albedo = lerp(params.colour0.rgb, params.colour1.rgb, t);
        shine = 0.95;
        gloss = 46.0;
    } else if (kind == 5u) {
        const float mottle = procFbm(position * 0.022, seed + 1u, 4u);
        const float broad = procFbm(position * 0.008, seed + 61u, 3u);
        float3 colour = lerp(params.colour0.rgb, params.colour1.rgb, mottle);
        colour = lerp(colour, params.colour2.rgb, broad * 0.35);
        const float cosine = cos(-0.38);
        const float sine = sin(-0.38);
        const float along = position.x * cosine + position.y * sine;
        const float across = -position.x * sine + position.y * cosine;
        const float fibre = procLatticeGradient2D(along * 0.09, across * 0.035, seed + 2u);
        const float tooth = procLatticeGradient2D(position.x * 0.33, position.y * 0.33, seed + 5u);
        colour *= 0.976 + 0.048 * fibre;
        colour *= 0.965 + 0.070 * tooth;
        const float edge = 1.0 - procSmoothStep(0.0, 30.0, -distance);
        const float burn = edge * (0.4 + 0.6 * procFbm(position * 0.09, seed + 9u, 3u));
        colour = lerp(colour, params.colour3.rgb, burn * 0.6);
        const float stain = procSmoothStep(0.62, 0.8, procFbm(position * 0.02, seed + 21u, 3u));
        colour = lerp(colour, params.colour3.rgb * 0.9, stain * 0.5);
        const float blot = procSmoothStep(0.55, 0.75, procFbm(position * 0.06, seed + 41u, 3u));
        colour = lerp(colour, params.colour2.rgb, blot * 0.35);
        albedo = colour;
        micro = (tooth - 0.5) * 0.42 + (fibre - 0.5) * 0.14 + (mottle - 0.5) * 0.16;
    }
    outputSamples[index * 2u] = float4(iconClamp01(albedo.x), iconClamp01(albedo.y),
        iconClamp01(albedo.z), micro);
    outputSamples[index * 2u + 1u] = float4(metal, shine, gloss, 0.0);
}
