// The hard-skinned sibling of `lambert.vert.hlsl` (`docs/graphics/RENDERING_ROADMAP.md` §5.1).
//
// Four influences, one palette matrix per joint, read from the storage buffer the forward pass
// declares at slot 0 of set 3. The palette is four `float4` columns per joint rather than a
// `StructuredBuffer<float4x4>`, because the column form is the same byte order the CPU palette
// already uploads (`SkinPalette::bytes()`) and it lowers on every target without a matrix-stride
// assumption.
//
// The blend is linear in the matrices: `sum(palette[joint_i] * weight_i)`. Weights are expected
// normalised by the importer; a shader-side normalisation would hide an asset error rather than
// report it, and the reference test pins the same sum. Normals take the 3x3 part of the blended
// matrix, and the world position answers the fragment shader's view vector.

[[vk::binding(0, 3)]] StructuredBuffer<float4> skinColumns : register(t0);
[[vk::binding(4, 2)]] cbuffer ObjectConstants : register(b4) {
    column_major float4x4 objectModel;
    float4 objectTint;
};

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
    [[vk::location(2)]] float4 colour : COLOR0;
    [[vk::location(3)]] uint4 joints : BLENDINDICES0;
    [[vk::location(4)]] float4 weights : BLENDWEIGHT0;
};

struct VsOutput {
    float4 position : SV_Position;
    [[vk::location(0)]] float3 normal : NORMAL;
    [[vk::location(1)]] float4 colour : COLOR0;
    [[vk::location(2)]] float3 worldPosition : TEXCOORD2;
};

float4x4 paletteMatrix(uint joint) {
    const uint base = joint * 4;
    return float4x4(skinColumns[base + 0], skinColumns[base + 1],
                    skinColumns[base + 2], skinColumns[base + 3]);
}

VsOutput main(VsInput input) {
    VsOutput output;
    const float4x4 skin = paletteMatrix(input.joints.x) * input.weights.x
                        + paletteMatrix(input.joints.y) * input.weights.y
                        + paletteMatrix(input.joints.z) * input.weights.z
                        + paletteMatrix(input.joints.w) * input.weights.w;
    const float4x4 combined = mul(objectModel, skin);
    const float4 world = mul(combined, float4(input.position, 1.0))
                       + float4(worldOrigin.xyz, 0.0);
    output.position = mul(viewProjection, world);
    output.normal = normalize(mul((float3x3)combined, input.normal));
    output.colour = input.colour * objectTint;
    output.worldPosition = world.xyz;
    return output;
}
