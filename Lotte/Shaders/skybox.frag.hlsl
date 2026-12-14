// Skybox: a fullscreen triangle maps each pixel to a world-space view ray and samples a cube.
//
// The output is linear radiance, like the forward pass, so the sky participates in bloom,
// tonemapping and AA instead of being a display-referred clear colour.

[[vk::binding(0, 0)]] TextureCube<float4> skyTexture : register(t0);
[[vk::binding(0, 1)]] SamplerState skySampler : register(s0);

cbuffer SkyConstants : register(b0) {
    column_major float4x4 inverseViewProjection;
    float4 skyParameters; // x intensity, yzw padding
};

struct VsOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float3 srgbToLinear(float3 value) {
    return float3(value.x <= 0.04045 ? value.x / 12.92 : pow((value.x + 0.055) / 1.055, 2.4),
                  value.y <= 0.04045 ? value.y / 12.92 : pow((value.y + 0.055) / 1.055, 2.4),
                  value.z <= 0.04045 ? value.z / 12.92 : pow((value.z + 0.055) / 1.055, 2.4));
}

float4 main(VsOutput input) : SV_Target {
    // The fullscreen vertex writes canonical clip space (+y up) and its uv has (0,0) at
    // top-left, so this is the matching NDC coordinate. A y-down backend mirrors the projection
    // and the triangle together, so the ray still agrees with the camera.
    const float2 ndc = float2(input.uv.x * 2.0 - 1.0, 1.0 - input.uv.y * 2.0);
    // The engine uses a zero-to-one depth range: near plane is clip z = 0, far plane z = 1.
    const float4 nearPoint = mul(inverseViewProjection, float4(ndc, 0.0, 1.0));
    const float4 farPoint = mul(inverseViewProjection, float4(ndc, 1.0, 1.0));
    const float3 direction = normalize(farPoint.xyz / farPoint.w - nearPoint.xyz / nearPoint.w);
    const float3 colour = srgbToLinear(skyTexture.Sample(skySampler, direction).rgb);
    return float4(colour * skyParameters.x, 1.0);
}
