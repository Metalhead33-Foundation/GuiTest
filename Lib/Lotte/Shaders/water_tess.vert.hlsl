// Water surface tessellation vertex stage: passes world-space triangle control points straight
// to `water_tess.hull.hlsl` so the hull stage can pick distance-adaptive edge factors in world units.
struct VsInput {
    [[vk::location(0)]] float3 position : POSITION;
};

struct HsPoint {
    [[vk::location(0)]] float3 position : POSITION;
};

HsPoint main(VsInput input) {
    HsPoint output;
    output.position = input.position;
    return output;
}
