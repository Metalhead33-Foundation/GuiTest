// Per-pixel procedural material texture generator.
// The recipes live in `procedural_material_eval.hlsl`; this module is the bounded dispatch entry.
#include "procedural_material_eval.hlsl"

[[vk::binding(0, 3)]] RWStructuredBuffer<float4> outputSamples : register(u0);
[[vk::binding(1, 3)]] StructuredBuffer<ProceduralMaterialBlock> settings : register(t1);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const ProceduralMaterialBlock block = settings[0];
    const uint width = block.recipeAndSize.y;
    const uint height = block.recipeAndSize.z;
    if (id.x >= width || id.y >= height) {
        return;
    }
    const float2 position = float2(float(id.x) + 0.5, float(id.y) + 0.5);
    const MaterialSampleResult sample = evaluateMaterial(block, position, block.params3.x);
    const uint index = id.y * width + id.x;
    outputSamples[index * 2u] = float4(sample.albedo, sample.micro);
    outputSamples[index * 2u + 1u] = float4(sample.metal, sample.shine, sample.gloss, 0.0);
}
