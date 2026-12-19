// Bounded fullscreen volumetric fog, mirroring `Lotte::Gfx::integrateFogSegment`.
[[vk::binding(0, 0)]] Texture2D<float4> sceneColour : register(t0);
[[vk::binding(1, 0)]] Texture2D<float> sceneDepth : register(t1);
[[vk::binding(0, 1)]] SamplerState fogSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer FogConstants : register(b0) {
    column_major float4x4 inverseViewProjection;
    float4 cameraPosition;
    float4 parameters;    // x density, y anisotropy, z max distance
    float4 scattering;    // rgb
    float4 lightDirection; // xyz
    float4 lightColour;   // rgb
    float4 texelSize;     // x/y one texel, z y-flip flag
};

struct VsOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float henyeyGreenstein(float cosTheta, float anisotropy) {
    const float g = clamp(anisotropy, -0.99, 0.99);
    const float denominator = 1.0 + g * g - 2.0 * g * cosTheta;
    return (1.0 - g * g) / (4.0 * 3.141592653589793 * denominator * sqrt(max(denominator, 1e-5)));
}

float4 main(VsOutput input) : SV_Target {
    // `texelSize.z` is the y-up flag: on a y-down backend the fullscreen triangle's attribute uv
    // counts up from the bottom and has to be flipped into the top-left uv the world
    // reconstruction below assumes. The texel read then flips the other way round.
    const float2 topLeftUv = texelSize.z > 0.5 ? input.uv : float2(input.uv.x, 1.0 - input.uv.y);
    const float2 sampleUv = texelSize.z > 0.5
        ? float2(topLeftUv.x, 1.0 - topLeftUv.y) : topLeftUv;
    const float3 colour = sceneColour.SampleLevel(fogSampler, sampleUv, 0).rgb;
    const float depth = sceneDepth.SampleLevel(fogSampler, sampleUv, 0);
    const float2 ndc = float2(topLeftUv.x * 2.0 - 1.0, 1.0 - topLeftUv.y * 2.0);
    const float4 clip = float4(ndc, depth, 1.0);
    // `inverseViewProjection` is the un-mirrored canonical view-projection, like the other
    // screen-space passes: a backend-mirrored matrix flips the reconstruction on Vulkan.
    const float4 world = mul(inverseViewProjection, clip);
    const float3 worldPosition = world.xyz / max(world.w, 1e-6);
    const float3 toPoint = worldPosition - cameraPosition.xyz;
    const float rawDistance = length(toPoint);
    const float distance = clamp(rawDistance, 0.0, max(parameters.z, 0.0));
    const float3 viewDirection = distance > 1e-5 ? toPoint / max(rawDistance, 1e-5)
        : float3(0.0, 0.0, -1.0);
    const float density = max(parameters.x, 0.0);
    const float transmittance = exp(-density * distance);
    const float3 lightDir = normalize(lightDirection.xyz);
    const float phase = henyeyGreenstein(dot(viewDirection, lightDir), parameters.y);
    const float3 inscatter = scattering.rgb * lightColour.rgb * phase * (1.0 - transmittance);
    return float4(colour * transmittance + inscatter, 1.0);
}
