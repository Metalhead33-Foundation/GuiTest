// Billboard vertex stage for the particle indirect draw.
// Particle data is four float4s per instance: position+age, velocity+lifetime, colour+size,
// reserved. A four-vertex quad's indexed vertex ids select the corner.
[[vk::binding(0, 3)]] StructuredBuffer<float4> particleData : register(t0);
[[vk::binding(0, 0)]] cbuffer ParticleCamera : register(b0) {
    column_major float4x4 viewProjection;
    float4 cameraRight;
    float4 cameraUp;
};

struct VsOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float4 colour : COLOR0;
    float2 screenUv : TEXCOORD1;
};

VsOutput main(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID) {
    const uint base = instanceId * 4u;
    const float4 positionAge = particleData[base + 0u];
    const float4 colourSize = particleData[base + 2u];
    float2 corner = float2((vertexId == 1u || vertexId == 2u) ? 1.0 : -1.0,
                           (vertexId >= 2u) ? 1.0 : -1.0);
    const float size = max(colourSize.w, 0.0);
    const float3 world = positionAge.xyz + cameraRight.xyz * corner.x * size
        + cameraUp.xyz * corner.y * size;
    const float4 clip = mul(viewProjection, float4(world, 1.0));
    VsOutput output;
    output.position = clip;
    output.uv = corner * 0.5 + 0.5;
    output.colour = float4(colourSize.rgb, 1.0);
    output.screenUv = float2(clip.x, -clip.y) / max(abs(clip.w), 1e-5) * 0.5 + 0.5;
    return output;
}
