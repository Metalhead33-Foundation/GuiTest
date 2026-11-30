// The compute probe in Slang: HLSL syntax plus one `[shader("compute")]` attribute,
// which is what Slang needs to pick the entry point up.
// Compiled with `slangc -target spirv -profile spirv_1_0`; see
// `docs/graphics/SHADER_PROVENANCE.md` §5.3 for why that profile is not enough.
[[vk::binding(0, 0)]] RWStructuredBuffer<float> values;
[numthreads(64, 1, 1)]
[shader("compute")]
void main(uint3 id : SV_DispatchThreadID) { values[id.x] += 1.0; }
