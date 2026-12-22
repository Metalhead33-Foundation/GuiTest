// Shared decode of one `Gfx::InstanceRecord` in its `Gfx::instanceTexels` texel form, used by
// `lambert_instanced.vert.hlsl` and `shadow_instanced.vert.hlsl` (§5.8).
//
// Four `float4` columns of the model matrix followed by one `float4` tint, five texels per
// instance, read from the storage buffer the instanced pipelines declare at slot 1 of set 3 and
// indexed by `SV_InstanceID`. The packed form is the one `Gfx::SkinPalette::texels()` already
// uses for its palette, so a module that reads a skin palette reads instances the same way.
//
// The element is a named struct rather than a bare `float4` on purpose: SPIRV-Cross names an
// anonymous storage block after its type (`type_StructuredBuffer_v4float`), which is the same
// block name the fragment module's probe grid gets at another binding - and a GL program whose
// two stages declare a same-named buffer block at different bindings fails to link with *buffer
// block with binding 5 has mismatching definitions*. The struct gives the vertex block its own
// name; the byte layout is unchanged.
#ifndef LOTTE_INSTANCE_COMMON_HLSL
#define LOTTE_INSTANCE_COMMON_HLSL

struct InstanceTexel {
    float4 value;
};
[[vk::binding(1, 3)]] StructuredBuffer<InstanceTexel> instanceTexels : register(t1);

struct InstanceTransform {
    float4x4 model;
    float4 tint;
};

// `Gfx::instanceTexels`: `Gfx::InstanceTexels` (five) texels per record.
InstanceTransform instanceRecord(uint instanceId) {
    const uint base = instanceId * 5u;
    InstanceTransform record;
    record.model = float4x4(instanceTexels[base + 0u].value, instanceTexels[base + 1u].value,
                            instanceTexels[base + 2u].value, instanceTexels[base + 3u].value);
    record.tint = instanceTexels[base + 4u].value;
    return record;
}

#endif // LOTTE_INSTANCE_COMMON_HLSL
