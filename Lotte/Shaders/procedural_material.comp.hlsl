// Per-pixel procedural material texture generator.
// Mirrors `Lotte/Procedural/LteMaterialLibrary.cpp` using the shared noise include; the CPU
// reference and packed parameter layout live in `Lotte/Procedural/LteMaterialGpu.hpp`.
#include "procedural_noise.hlsl"

struct ProceduralMaterialBlock {
    uint4 recipeAndSize; // x recipe, y width, z height, w seed
    float4 colour0;
    float4 colour1;
    float4 colour2;
    float4 colour3;
    float4 params0;
    float4 params1;
    float4 params2;
    float4 params3; // x signed distance for edge-gated recipes
};

[[vk::binding(0, 3)]] RWStructuredBuffer<float4> outputSamples : register(u0);
[[vk::binding(1, 3)]] StructuredBuffer<ProceduralMaterialBlock> settings : register(t1);

struct MaterialSampleResult {
    float3 albedo;
    float micro;
    float metal;
    float shine;
    float gloss;
};

MaterialSampleResult defaultSample() {
    MaterialSampleResult sample;
    sample.albedo = float3(1.0, 1.0, 1.0);
    sample.micro = 0.0;
    sample.metal = 0.0;
    sample.shine = 0.0;
    sample.gloss = 20.0;
    return sample;
}

MaterialSampleResult evaluateWood(ProceduralMaterialBlock block, float2 position) {
    const uint seed = block.recipeAndSize.w;
    const float3 earlyWood = block.colour0.rgb;
    const float3 lateWood = block.colour1.rgb;
    const float ringsPerPixel = block.params0.x;
    const float warpScale = block.params0.y;
    const float grainAngle = block.params0.z;
    const float fibreScale = block.params0.w;
    const float poreStrength = block.params1.x;
    const float2 local = procRotated(position, grainAngle);
    const float warp = procFbm(local * 0.004, seed + 3u, 4u) - 0.5;
    const float ringPhase = local.y * ringsPerPixel + warp * warpScale;
    const float band = procSmoothStep(0.55, 0.95, procSineWave(ringPhase));
    float3 colour = procLerp3(earlyWood, lateWood, band);
    const float fibre = procDetail(float2(local.x * 0.02, local.y * fibreScale), seed + 7u);
    const float pore = procSmoothStep(0.82, 0.96, procCellHash(position, 0.6, seed + 11u))
        * poreStrength;
    colour *= 0.93 + 0.14 * fibre;
    colour *= 1.0 - 0.35 * pore;
    MaterialSampleResult sample;
    sample.albedo = clamp(colour, 0.0, 1.0);
    sample.micro = (band - 0.5) * 0.35 + (fibre - 0.5) * 0.25 - pore * 0.5;
    sample.metal = 0.0;
    sample.shine = 0.0;
    sample.gloss = 18.0;
    return sample;
}

MaterialSampleResult evaluateMarble(ProceduralMaterialBlock block, float2 position) {
    const uint seed = block.recipeAndSize.w;
    const float3 base = block.colour0.rgb;
    const float3 veinColour = block.colour1.rgb;
    const float veinFrequency = block.params0.x;
    const float turbulence = block.params0.y;
    const float sharpness = block.params0.z;
    const float angle = block.params0.w;
    const float2 local = procRotated(position, angle);
    const float warpA = procFbm(position * 0.003, seed + 1u, 4u) - 0.5;
    const float warpB = procFbm(position * 0.004, seed + 2u, 5u) - 0.5;
    const float phase = (local.x + local.y * 0.35) * veinFrequency
        + turbulence * (warpA + warpB);
    const float ridge = abs(procSineWave(phase) * 2.0 - 1.0);
    const float vein = 1.0 - procSmoothStep(0.0, sharpness, ridge);
    const float cloud = procFbm(position * 0.01, seed + 5u, 3u);
    float3 colour = procLerp3(base, veinColour, vein * 0.9);
    colour = procLerp3(colour, colour * 1.10, cloud * 0.30);
    MaterialSampleResult sample;
    sample.albedo = clamp(colour, 0.0, 1.0);
    sample.micro = vein * 0.12 - (cloud - 0.5) * 0.18;
    sample.metal = 0.0;
    sample.shine = 0.25;
    sample.gloss = 34.0;
    return sample;
}

MaterialSampleResult evaluateGranite(ProceduralMaterialBlock block, float2 position) {
    const uint seed = block.recipeAndSize.w;
    const float3 base = block.colour0.rgb;
    const float3 dark = block.colour1.rgb;
    const float3 light = block.colour2.rgb;
    const float speckleScale = block.params0.x;
    const float speckleDensity = block.params0.y;
    const float mottleScale = block.params0.z;
    const float mottle = procFbm(position * mottleScale, seed + 1u, 4u);
    float3 colour = procLerp3(base * 0.86, base * 1.12, mottle);
    const float density = clamp(speckleDensity, 0.0, 1.0);
    const float darkSpeck = procCellHash(position, speckleScale, seed + 2u);
    const float lightSpeck = procCellHash(position, speckleScale, seed + 3u);
    if (darkSpeck > 1.0 - density * 0.5) {
        colour = procLerp3(colour, dark, 0.75);
    }
    if (lightSpeck > 1.0 - density * 0.3) {
        colour = procLerp3(colour, light, 0.60);
    }
    MaterialSampleResult sample;
    sample.albedo = clamp(colour, 0.0, 1.0);
    const float speck = procSmoothStep(0.55, 0.75, max(darkSpeck, lightSpeck));
    sample.micro = (mottle - 0.5) * 0.16 + speck * 0.10;
    sample.metal = 0.0;
    sample.shine = 0.0;
    sample.gloss = 14.0;
    return sample;
}

MaterialSampleResult evaluateBrushedMetal(ProceduralMaterialBlock block, float2 position,
                                          float signedDistance) {
    const uint seed = block.recipeAndSize.w;
    const float3 base = block.colour0.rgb;
    const float3 rust = block.colour1.rgb;
    const float brushAngle = block.params0.x;
    const float brushScale = block.params0.y;
    const float scratchDensity = block.params0.z;
    const float rustStrength = block.params0.w;
    const float rustWidth = block.params1.x;
    const float polish = block.params1.y;
    const float2 local = procRotated(position, brushAngle);
    const float streak = procDetail(float2(local.x * 0.02, local.y * brushScale), seed + 1u);
    const float fine = procDetail(float2(local.x * 0.4, local.y * 3.0), seed + 2u);
    const float scratchLine = procCellRandom2D(int(floor(local.y * 0.55)), 0, seed + 3u);
    const float scratch = procSmoothStep(0.90, 0.99, scratchLine)
        * clamp(scratchDensity, 0.0, 1.0);
    float3 colour = base * (0.88 + 0.18 * streak);
    colour = procLerp3(colour, base * 1.22, fine * 0.25);
    colour = procLerp3(colour, colour * 0.55, scratch);
    float corrosion = 0.0;
    if (rustStrength > 0.0) {
        const float edge = 1.0 - procSmoothStep(0.0, rustWidth, -signedDistance);
        const float patch = procSmoothStep(0.45, 0.75,
            procFbm(position * 0.05, seed + 5u, 4u));
        corrosion = clamp(edge * patch * rustStrength, 0.0, 1.0);
        colour = procLerp3(colour, rust, corrosion);
    }
    MaterialSampleResult sample;
    sample.albedo = clamp(colour, 0.0, 1.0);
    sample.metal = 1.0 - corrosion;
    sample.shine = 0.55 * (1.0 - corrosion);
    sample.gloss = procLerp(polish * 60.0, 6.0, corrosion);
    sample.micro = (streak - 0.5) * 0.16 + (fine - 0.5) * 0.10 - scratch * 0.35;
    return sample;
}

MaterialSampleResult evaluateBrick(ProceduralMaterialBlock block, float2 position) {
    const uint seed = block.recipeAndSize.w;
    const float3 mortarColour = block.colour0.rgb;
    const float3 brickDark = block.colour1.rgb;
    const float3 brickLight = block.colour2.rgb;
    const float brickWidth = block.params0.x;
    const float brickHeight = block.params0.y;
    const float mortarWidth = block.params0.z;
    const float relief = block.params0.w;
    const float variation = block.params1.x;
    const float angle = block.params1.y;
    const float rough = procFbm(position * 0.08, seed + 2u, 3u);
    if (!(brickWidth > 0.0) || !(brickHeight > 0.0)) {
        MaterialSampleResult flat = defaultSample();
        flat.albedo = clamp(mortarColour * (0.84 + 0.22 * rough), 0.0, 1.0);
        return flat;
    }
    const float2 local = procRotated(position, angle);
    const float row = floor(local.y / brickHeight);
    const float offset = ((int(row) & 1) != 0) ? brickWidth * 0.5 : 0.0;
    const float shiftedX = local.x + offset;
    const float column = floor(shiftedX / brickWidth);
    const float inX = shiftedX - column * brickWidth;
    const float inY = local.y - row * brickHeight;
    const float edge = min(min(inX, brickWidth - inX), min(inY, brickHeight - inY));
    const float mortar = 1.0 - procSmoothStep(mortarWidth * 0.5, mortarWidth, edge);
    const float cellVariation = procCellRandom2D(int(column), int(row), seed + 1u);
    const float tone = clamp(0.30 + 0.55 * cellVariation
        + (rough - 0.5) * 0.5 * clamp(variation, 0.0, 1.0), 0.0, 1.0);
    float3 brick = procLerp3(brickDark, brickLight, tone);
    brick *= 0.94 + 0.12 * rough;
    const float3 joint = mortarColour * (0.84 + 0.22 * rough);
    MaterialSampleResult sample;
    sample.albedo = clamp(procLerp3(brick, joint, mortar), 0.0, 1.0);
    sample.micro = (1.0 - mortar) * relief * 0.35 + (rough - 0.5) * 0.22 - mortar * 0.30;
    sample.metal = 0.0;
    sample.shine = 0.0;
    sample.gloss = 4.0;
    return sample;
}

MaterialSampleResult evaluateSand(ProceduralMaterialBlock block, float2 position) {
    const uint seed = block.recipeAndSize.w;
    const float rippleScale = block.params0.x;
    const float2 local = procRotated(position, 0.3);
    const float warp = procFbm(local * 0.01, seed + 1u, 3u) * 3.0;
    const float ripple = procTriangleWave(local.x * 0.05 * rippleScale + warp);
    const float grain = procCellHash(position, 1.2, seed + 2u);
    const float3 dark = float3(0.62, 0.51, 0.33);
    const float3 light = float3(0.86, 0.76, 0.55);
    float3 colour = procLerp3(dark, light, clamp(0.30 + 0.45 * ripple + 0.25 * grain, 0.0, 1.0));
    const float speck = procSmoothStep(0.90, 1.0, procCellHash(position, 0.8, seed + 3u));
    colour = procLerp3(colour, float3(0.45, 0.38, 0.28), speck * 0.35);
    MaterialSampleResult sample;
    sample.albedo = clamp(colour, 0.0, 1.0);
    sample.micro = (ripple - 0.5) * 0.22 + (grain - 0.5) * 0.12;
    sample.metal = 0.0;
    sample.shine = 0.0;
    sample.gloss = 2.0;
    return sample;
}

MaterialSampleResult evaluateSnow(ProceduralMaterialBlock block, float2 position) {
    const uint seed = block.recipeAndSize.w;
    const float drift = procFbm(position * 0.02, seed + 1u, 4u);
    const float sparkle = procSmoothStep(0.965, 1.0,
        procCellHash(position, 0.9, seed + 2u));
    float3 colour = procLerp3(float3(0.78, 0.84, 0.94), float3(0.98, 0.99, 1.0), drift);
    colour += sparkle * 0.25;
    MaterialSampleResult sample;
    sample.albedo = clamp(colour, 0.0, 1.0);
    sample.micro = (drift - 0.5) * 0.30 + sparkle * 0.10;
    sample.metal = 0.0;
    sample.shine = 0.15;
    sample.gloss = 12.0;
    return sample;
}

MaterialSampleResult evaluateDirt(ProceduralMaterialBlock block, float2 position) {
    const uint seed = block.recipeAndSize.w;
    const float clump = procFbm(position * 0.03, seed + 1u, 4u);
    const float pebble = procSmoothStep(0.93, 1.0,
        procCellHash(position, 0.7, seed + 2u));
    const float ridge = abs(procFbm(position * 0.02, seed + 3u, 3u) - 0.5) * 2.0;
    const float crack = 1.0 - procSmoothStep(0.0, 0.09, ridge);
    float3 colour = procLerp3(float3(0.30, 0.23, 0.16), float3(0.48, 0.38, 0.26), clump);
    colour = procLerp3(colour, float3(0.55, 0.52, 0.48), pebble);
    colour *= 1.0 - crack * 0.55;
    MaterialSampleResult sample;
    sample.albedo = clamp(colour, 0.0, 1.0);
    sample.micro = (clump - 0.5) * 0.28 + pebble * 0.18 - crack * 0.35;
    sample.metal = 0.0;
    sample.shine = 0.0;
    sample.gloss = 3.0;
    return sample;
}

MaterialSampleResult evaluateWater(ProceduralMaterialBlock block, float2 position) {
    const uint seed = block.recipeAndSize.w;
    const float rippleScale = block.params0.x;
    const float rippleA = procSineWave(
        (position.x * 0.8 + position.y * 0.35) * 0.05 * rippleScale
        + procFbm(position * 0.01, seed + 1u, 3u) * 4.0);
    const float rippleB = procSineWave(
        (position.x * -0.4 + position.y * 0.9) * 0.07 * rippleScale
        + procFbm(position * 0.013, seed + 2u, 3u) * 3.0);
    const float waves = clamp((rippleA + rippleB) * 0.5, 0.0, 1.0);
    const float foam = procSmoothStep(0.86, 1.0, waves)
        * procSmoothStep(0.5, 0.8, procFbm(position * 0.02, seed + 3u, 3u));
    float3 colour = procLerp3(float3(0.03, 0.14, 0.20), float3(0.16, 0.42, 0.48), waves);
    colour = procLerp3(colour, float3(0.95, 0.97, 1.0), foam);
    MaterialSampleResult sample;
    sample.albedo = clamp(colour, 0.0, 1.0);
    sample.micro = (waves - 0.5) * 0.18;
    sample.metal = 0.10;
    sample.shine = 1.0;
    sample.gloss = 70.0;
    return sample;
}

MaterialSampleResult evaluateCloud(ProceduralMaterialBlock block, float2 position) {
    const uint seed = block.recipeAndSize.w;
    const float coverageBias = clamp(block.params0.x, 0.0, 1.0);
    const float base = procFbm(position * 0.006, seed + 1u, 6u);
    const float texture = procFbm(position * 0.03, seed + 2u, 4u);
    const float coverage = clamp(
        (base * 0.72 + texture * 0.28 - (1.0 - coverageBias)) * 1.8, 0.0, 1.0);
    const float3 colour = procLerp3(float3(0.52, 0.55, 0.63), float3(1.0, 1.0, 1.0), coverage);
    MaterialSampleResult sample;
    sample.albedo = clamp(colour, 0.0, 1.0);
    sample.micro = (texture - 0.5) * 0.20;
    sample.metal = 0.0;
    sample.shine = 0.0;
    sample.gloss = 6.0;
    return sample;
}

MaterialSampleResult evaluateGalaxy(ProceduralMaterialBlock block, float2 position) {
    const uint seed = block.recipeAndSize.w;
    const float bandAngle = block.params0.x;
    const float2 local = procRotated(position, bandAngle);
    const float warp = procFbm(position * 0.003, seed + 1u, 4u) - 0.5;
    const float bandPhase = local.y * 0.004 + warp * 1.6;
    const float band = procSmoothStep(0.25, 0.75, procSineWave(bandPhase));
    const float nebula = procFbm(position * 0.006, seed + 2u, 5u);
    float3 colour = procLerp3(float3(0.02, 0.02, 0.05),
        float3(0.16, 0.11, 0.28), band * nebula);
    colour = procLerp3(colour, float3(0.45, 0.25, 0.50), band * band * nebula * 0.6);
    const float star = procCellHash(position, 1.5, seed + 3u);
    if (star > 0.993) {
        const float brightness = clamp((star - 0.993) / 0.007, 0.0, 1.0);
        colour = procLerp3(colour, float3(1.0, 1.0, 1.0), brightness);
    }
    MaterialSampleResult sample;
    sample.albedo = clamp(colour, 0.0, 1.0);
    sample.micro = (nebula - 0.5) * 0.08;
    sample.metal = 0.0;
    sample.shine = 0.0;
    sample.gloss = 8.0;
    return sample;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const ProceduralMaterialBlock block = settings[0];
    const uint recipe = block.recipeAndSize.x;
    const uint width = block.recipeAndSize.y;
    const uint height = block.recipeAndSize.z;
    if (id.x >= width || id.y >= height) {
        return;
    }
    const float2 position = float2(float(id.x) + 0.5, float(id.y) + 0.5);
    const float signedDistance = block.params3.x;
    MaterialSampleResult sample = defaultSample();
    if (recipe == 0u) {
        sample = evaluateWood(block, position);
    } else if (recipe == 1u) {
        sample = evaluateMarble(block, position);
    } else if (recipe == 2u) {
        sample = evaluateGranite(block, position);
    } else if (recipe == 3u) {
        sample = evaluateBrushedMetal(block, position, signedDistance);
    } else if (recipe == 4u) {
        sample = evaluateBrick(block, position);
    } else if (recipe == 5u) {
        sample = evaluateSand(block, position);
    } else if (recipe == 6u) {
        sample = evaluateSnow(block, position);
    } else if (recipe == 7u) {
        sample = evaluateDirt(block, position);
    } else if (recipe == 8u) {
        sample = evaluateWater(block, position);
    } else if (recipe == 9u) {
        sample = evaluateCloud(block, position);
    } else if (recipe == 10u) {
        sample = evaluateGalaxy(block, position);
    }
    const uint index = id.y * width + id.x;
    outputSamples[index * 2u] = float4(sample.albedo, sample.micro);
    outputSamples[index * 2u + 1u] = float4(sample.metal, sample.shine, sample.gloss, 0.0);
}
