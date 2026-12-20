// Clip-space box visibility: the rule `gpu_cull.comp.hlsl` votes with, and the HLSL twin of
// `Elv::Util::clipBoxVisible` (`Elvavena/Util/Math/ElvFrustum.hpp`).
//
// A box is outside only when all eight corners are outside the same clip half-space; a corner
// behind (or on) the eye plane keeps the box, because projected corners are not a usable test
// there. Only x and y are padded by `ndcMargin` (the GPU-driven vote keeps a box just off-screen
// so its geometry/shadow is not popped); near and far stay at `z in [0, w]`.
#ifndef LOTTE_CLIP_VOLUME_HLSL
#define LOTTE_CLIP_VOLUME_HLSL

bool procClipBoxVisible(float4x4 viewProjection, float3 minimum, float3 maximum, float ndcMargin) {
    const float extent = 1.0 + max(ndcMargin, 0.0);
    bool anyInside = false;
    bool outsideLeft = true;
    bool outsideRight = true;
    bool outsideBottom = true;
    bool outsideTop = true;
    bool outsideNear = true;
    bool outsideFar = true;
    for (uint corner = 0u; corner < 8u; ++corner) {
        const float3 position = float3(
            (corner & 1u) != 0u ? maximum.x : minimum.x,
            (corner & 2u) != 0u ? maximum.y : minimum.y,
            (corner & 4u) != 0u ? maximum.z : minimum.z);
        const float4 clip = mul(viewProjection, float4(position, 1.0));
        if (clip.w <= 1e-6) {
            return true; // behind or on the eye plane: conservative keep
        }
        outsideLeft = outsideLeft && clip.x < -extent * clip.w;
        outsideRight = outsideRight && clip.x > extent * clip.w;
        outsideBottom = outsideBottom && clip.y < -extent * clip.w;
        outsideTop = outsideTop && clip.y > extent * clip.w;
        outsideNear = outsideNear && clip.z < 0.0;
        outsideFar = outsideFar && clip.z > clip.w;
        if (!outsideLeft && !outsideRight && !outsideBottom && !outsideTop
            && !outsideNear && !outsideFar) {
            anyInside = true;
        }
    }
    return anyInside || !(outsideLeft || outsideRight || outsideBottom || outsideTop
        || outsideNear || outsideFar);
}

#endif // LOTTE_CLIP_VOLUME_HLSL
