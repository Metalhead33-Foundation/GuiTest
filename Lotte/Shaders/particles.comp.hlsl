// GPU particle integration, mirroring `Gfx::updateParticles`.
// Four float4s per particle: position+age, velocity+lifetime, colour+size, reserved.
struct ParticleSettingsBlock {
    float4 gravityAndDrag; // xyz gravity, w drag
    float4 parameters;     // x deltaSeconds, y maxParticles
};

[[vk::binding(0, 3)]] RWStructuredBuffer<float4> particleData : register(u0);
[[vk::binding(1, 3)]] StructuredBuffer<ParticleSettingsBlock> settings : register(t1);
[[vk::binding(2, 3)]] RWStructuredBuffer<uint> indirectArguments : register(u2);

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const uint maxParticles = uint(max(settings[0].parameters.y, 1.0));
    if (id.x >= maxParticles) {
        return;
    }
    const uint base = id.x * 4u;
    float4 positionAge = particleData[base + 0u];
    float4 velocityLife = particleData[base + 1u];
    const float4 colourSize = particleData[base + 2u];
    const float dt = max(settings[0].parameters.x, 0.0);
    const float drag = clamp(settings[0].gravityAndDrag.w, 0.0, 10.0);
    const float3 gravity = settings[0].gravityAndDrag.xyz;
    positionAge.w += dt;
    if (velocityLife.w > 0.0 && positionAge.w >= velocityLife.w) {
        positionAge.w = 0.0;
        positionAge.xyz = float3(0.0, 0.0, 0.0);
        velocityLife.xyz = float3(0.0, 0.0, 0.0);
    } else {
        velocityLife.xyz += gravity * dt;
        velocityLife.xyz *= exp(-drag * dt);
        positionAge.xyz += velocityLife.xyz * dt;
    }
    particleData[base + 0u] = positionAge;
    particleData[base + 1u] = velocityLife;
    particleData[base + 2u] = colourSize;
    particleData[base + 3u] = particleData[base + 3u];
    if (id.x == 0u) {
        indirectArguments[0] = 6u;       // quad indices
        indirectArguments[1] = maxParticles;
        indirectArguments[2] = 0u;
        indirectArguments[3] = 0u;
        indirectArguments[4] = 0u;
    }
}
