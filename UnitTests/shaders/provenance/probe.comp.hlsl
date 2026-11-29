// The compute probe: one SSBO at set 0, binding 0, incremented in place.
// This is the smallest descriptor path the engine has, and every producer in
// `docs/graphics/SHADER_PROVENANCE.md` is measured with this exact program.
[[vk::binding(0, 0)]] RWStructuredBuffer<float> values;
[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) { values[id.x] += 1.0; }
