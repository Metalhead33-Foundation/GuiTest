// The vertex probe: positions read from an SSBO at set 0, binding 0.
// `SV_VertexID` is the only input, which is what makes this the smallest vertex
// path Kaldi's HAL describes (one storage buffer, no vertex attributes).
[[vk::binding(0, 0)]] StructuredBuffer<float2> positions;
struct VsOut { float4 position : SV_Position; };
VsOut main(uint id : SV_VertexID) { VsOut o; o.position = float4(positions[id], 0.0, 1.0); return o; }
