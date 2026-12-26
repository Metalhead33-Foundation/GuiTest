// Dynamic motion-vector fragment stage (`Gfx::VelocityPass::recordDynamic`).
//
// Writes `currentSampleUv - previousSampleUv` into the `RG16F` velocity texture using the exact
// same UV convention as `velocity.comp.hlsl` and `Lotte::Gfx::dynamicScreenVelocity`.
#include "reprojection_common.hlsl"

struct FsInput {
    [[vk::location(0)]] float4 currentClip : TEXCOORD0;
    [[vk::location(1)]] float4 previousClip : TEXCOORD1;
    [[vk::location(2)]] float yUp : TEXCOORD2;
};

float4 main(FsInput input) : SV_Target {
    if (input.currentClip.w <= 1e-5 || input.previousClip.w <= 1e-5) {
        return float4(0.0, 0.0, 0.0, 1.0);
    }
    const float2 curNdc = input.currentClip.xy / input.currentClip.w;
    const float2 prevNdc = input.previousClip.xy / input.previousClip.w;
    const float2 curTopLeft = float2(curNdc.x * 0.5 + 0.5, 0.5 - curNdc.y * 0.5);
    const float2 prevTopLeft = float2(prevNdc.x * 0.5 + 0.5, 0.5 - prevNdc.y * 0.5);
    const float2 velocity = reprojectionSampleUv(curTopLeft, input.yUp)
                          - reprojectionSampleUv(prevTopLeft, input.yUp);
    return float4(velocity, 0.0, 1.0);
}
