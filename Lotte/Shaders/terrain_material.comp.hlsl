// GPU terrain layer composition: caller-owned elevation buffer plus up to N packed procedural
// layer blocks. Mirrors `terrainMaterial` in `LteMaterialLibrary.cpp`.
#include "procedural_material_eval.hlsl"

struct TerrainSettings {
    uint4 parameters; // x width, y height, z layerCount, w maxLayers
    float4 blend;     // x blendWidth, y signedDistance, z/w reserved
};

[[vk::binding(0, 3)]] RWStructuredBuffer<float4> outputSamples : register(u0);
[[vk::binding(1, 3)]] StructuredBuffer<float> elevation : register(t1);
[[vk::binding(2, 3)]] StructuredBuffer<ProceduralMaterialBlock> layers : register(t2);
[[vk::binding(3, 3)]] StructuredBuffer<float> edges : register(t3);
[[vk::binding(4, 3)]] StructuredBuffer<TerrainSettings> settings : register(t4);

MaterialSampleResult blendTerrain(MaterialSampleResult lower, MaterialSampleResult higher,
                                  float t) {
    MaterialSampleResult blended;
    blended.albedo = clamp(procLerp3(lower.albedo, higher.albedo, t), 0.0, 1.0);
    blended.micro = procLerp(lower.micro, higher.micro, t);
    blended.metal = procLerp(lower.metal, higher.metal, t);
    blended.shine = procLerp(lower.shine, higher.shine, t);
    blended.gloss = procLerp(lower.gloss, higher.gloss, t);
    return blended;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const TerrainSettings block = settings[0];
    const uint width = block.parameters.x;
    const uint height = block.parameters.y;
    const uint layerCount = block.parameters.z;
    if (id.x >= width || id.y >= height) {
        return;
    }
    const uint index = id.y * width + id.x;
    const float2 position = float2(float(id.x) + 0.5, float(id.y) + 0.5);
    const float signedDistance = block.blend.y;
    MaterialSampleResult sample = defaultSample();
    if (layerCount > 0u) {
        const float sampleHeight = elevation[index];
        uint upper = 0u;
        while (upper < layerCount && sampleHeight > edges[upper]) {
            ++upper;
        }
        if (upper == 0u) {
            sample = evaluateMaterial(layers[0], position, signedDistance);
        } else if (upper >= layerCount) {
            sample = evaluateMaterial(layers[layerCount - 1u], position, signedDistance);
        } else {
            const MaterialSampleResult lower =
                evaluateMaterial(layers[upper - 1u], position, signedDistance);
            const MaterialSampleResult higher =
                evaluateMaterial(layers[upper], position, signedDistance);
            const float edge = edges[upper - 1u];
            const float t = block.blend.x > 0.0
                ? procSmoothStep(edge, edge + block.blend.x, sampleHeight) : 1.0;
            sample = blendTerrain(lower, higher, t);
        }
    }
    outputSamples[index * 2u] = float4(sample.albedo, sample.micro);
    outputSamples[index * 2u + 1u] = float4(sample.metal, sample.shine, sample.gloss, 0.0);
}
