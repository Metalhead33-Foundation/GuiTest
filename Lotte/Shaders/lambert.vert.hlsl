// The Lambert surface function's vertex stage (`docs/graphics/RENDERING_ROADMAP.md` §7.2).
//
// Inputs are the three channels the surface pass requires - position, normal, vertex colour - at
// the locations `VertexLayoutBuilder` gives them (its canonical order is position, normal,
// colour). No model matrix: the pass draws world-space geometry, and object-to-world is a
// per-object uniform that arrives with instancing (§5.8), not with the first frame.
//
// The frame block is `Gfx::FrameUniforms`, member for member: `mat4 viewProjection`, then the
// light direction, the light colour, the ambient term and the camera position. `column_major` is
// HLSL's default for a cbuffer and is stated here because it is what makes the uploaded bytes
// exactly glm's `mat4` (four columns of four floats) on every backend.
//
// The world position is passed through because GGX needs a view vector; the geometry is already in
// world space, so `position` *is* the world position - there is no inverse to compute.

[[vk::binding(0, 2)]] cbuffer FrameConstants : register(b0) {
    column_major float4x4 viewProjection;
    column_major float4x4 lightViewProjection; // the shadow map's camera (step 4)
    column_major float4x4 lightViewProjection1;
    column_major float4x4 lightViewProjection2;
    float4 lightDirection;
    float4 lightColour;
    float4 ambient;
    float4 cameraPosition;
    float4 shadowParameters; // x enabled, y one texel, z normal bias, w slope bias
    float4 shadowCascadeSplits;
    column_major float4x4 spotViewProjection;
    float4 spotShadowParameters;
    float4 fogParameters;
    float4 environmentParameters;
    column_major float4x4 pointViewProjection[6];
    float4 pointShadowParameters;
    float4 alphaTestParameters;
    float4 worldOrigin; // xyz floating-origin translation added back to local positions
    float4 probeBoundsMin; // xyz probe grid minimum, w 1 when a probe grid is bound
    float4 probeBoundsMax; // xyz probe grid maximum
    float4 probeCounts;    // xyz probe counts; a zero count disables the probe lookup
    float4 shadowAtlas;    // x/y cascade atlas columns/rows, z spot columns, w point columns
    float4 shadowQuality;  // x PCF grid size, y spot rows, z point rows, w filter mode
    float4 shadowFilterParameters; // PCSS: lightSize, blockerRadius, samples, maxPenumbra; VSM: minVariance, bleed
    float4 spotShadowArrayParameters[4];
    column_major float4x4 spotShadowViewProjections[4];
    float4 pointShadowArrayParameters[4];
    column_major float4x4 pointShadowViewProjections[24];
};

struct VsInput {
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float3 normal : NORMAL;
    [[vk::location(2)]] float4 tangent : TANGENT;
    [[vk::location(3)]] float4 colour : COLOR0;
    // The surface's texture coordinates. The material maps all use set 0 today; the per-map
    // transform remains a material uniform so a single layout serves every map.
    [[vk::location(4)]] float2 uv : TEXCOORD0;
    [[vk::location(5)]] float2 uv1 : TEXCOORD1;
};

struct VsOutput {
    float4 position : SV_Position;
    [[vk::location(0)]] float3 normal : NORMAL;
    [[vk::location(1)]] float4 colour : COLOR0;
    [[vk::location(2)]] float3 worldPosition : TEXCOORD2;
    [[vk::location(3)]] float2 uv : TEXCOORD0;
    [[vk::location(4)]] float4 tangent : TANGENT;
    [[vk::location(5)]] float2 uv1 : TEXCOORD1;
};

VsOutput main(VsInput input) {
    VsOutput output;
    // The camera's projection is already adapted to the backend's clip space and depth range
    // (`Gfx::Camera`), so clip space is `viewProjection * position` and nothing else.
    const float3 world = input.position + worldOrigin.xyz;
    output.position = mul(viewProjection, float4(world, 1.0));
    output.normal = input.normal;
    output.colour = input.colour;
    output.worldPosition = world;
    output.uv = input.uv;
    output.uv1 = input.uv1;
    output.tangent = input.tangent;
    return output;
}

