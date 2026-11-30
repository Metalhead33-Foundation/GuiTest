// The vertex probe in Slang. This is the probe with the documented failure: Slang
// emits `OpCapability DrawParameters` for `SV_VertexID` (it uses `BaseVertex`), and
// SPIRV-Cross refuses that in an ES profile.
[[vk::binding(0, 0)]] StructuredBuffer<float2> positions;
struct VsOut { float4 position : SV_Position; };
[shader("vertex")]
VsOut main(uint id : SV_VertexID) { VsOut o; o.position = float4(positions[id], 0.0, 1.0); return o; }
