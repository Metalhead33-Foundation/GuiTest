// Shared vertex-stage palette gather for the hard-skinned vertex variants.
//
// Two independent switches are defined by the including module before this file is read:
//
//   payload form      LOTTE_SKIN_MATRIX (default) or LOTTE_SKIN_DUAL_QUATERNION
//   device binding    LOTTE_SKIN_STORAGE (default: slot 0 of set 3) or LOTTE_SKIN_TEXTURE
//                     (the RGBA32F image at `Gfx::SkinPaletteTextureSlot`, vertex stage)
//
// The four combinations are the four vertex modules of a skinned pass
// (`ForwardPass::createSkinned`, `ShadowPass::createSkinned`):
// `<name>_skinned.vert` (matrix, storage), `<name>_skinned_tex.vert` (matrix, texture),
// `<name>_skinned_dq.vert` (dual quaternion, storage) and `<name>_skinned_dq_tex.vert`
// (dual quaternion, texture). The payload is `Gfx::SkinPalette`: one `mat4` per joint (four
// `float4` columns) or one dual quaternion per joint (real, dual). `SkinPalette::payload()`
// and `SkinPalette::texels()` produce exactly these bytes; the texture is four texels wide for
// a matrix, two for a dual quaternion, with one row per joint and column `x` at texel `(x, j)`.
//
// `skinMatrix()` is the one entry a skinned vertex module calls. A matrix palette blends the
// four influence matrices linearly. A dual-quaternion palette blends the quaternions instead:
// they are sign-aligned to the first non-zero influence (so neighbouring joints do not cancel
// on a short arc), summed, normalised, and converted to a matrix once - the arithmetic
// `DualQuaternion::toMatrix()` mirrors on the CPU for a single joint.
#ifndef LOTTE_SKIN_COMMON_HLSL
#define LOTTE_SKIN_COMMON_HLSL

#if defined(LOTTE_SKIN_TEXTURE)
// The texture form: `Texture2D.Load` takes the texel directly, so the fetch needs no sampler and
// the `vertex` stage can stay inside the 16 texture units GL guarantees it.
[[vk::binding(15, 0)]] Texture2D<float4> skinTexels : register(t15);

float4 skinTexel(uint x, uint joint) {
    return skinTexels.Load(int3(int(x), int(joint), 0));
}
#else
// The storage form: the palette SSBO at slot 0 of set 3. The named struct gives the block its
// own SPIRV-Cross name (`instance_common.hlsl` explains why a bare `float4` would not do).
struct SkinTexel {
    float4 value;
};
[[vk::binding(0, 3)]] StructuredBuffer<SkinTexel> skinColumns : register(t0);

float4 skinTexel(uint x, uint joint) {
#if defined(LOTTE_SKIN_DUAL_QUATERNION)
    return skinColumns[joint * 2u + x].value;
#else
    return skinColumns[joint * 4u + x].value;
#endif
}
#endif

#if defined(LOTTE_SKIN_DUAL_QUATERNION)

// Hamilton product of two `xyzw` quaternions (`Gfx::DualQuaternion`'s CPU mirror uses this form).
float4 skinQuatMultiply(float4 left, float4 right) {
    return float4(
        left.w * right.x + left.x * right.w + left.y * right.z - left.z * right.y,
        left.w * right.y - left.x * right.z + left.y * right.w + left.z * right.x,
        left.w * right.z + left.x * right.y - left.y * right.x + left.z * right.w,
        left.w * right.w - left.x * right.x - left.y * right.y - left.z * right.z);
}

// The rigid matrix `[R | t]` a normalised dual quaternion encodes. Each `float4` is a CPU column,
// the convention `float4x4(skinColumns[0..3])` already follows for the matrix palette.
float4x4 skinMatrixFromDualQuaternion(float4 real, float4 dual) {
    const float x = real.x, y = real.y, z = real.z, w = real.w;
    const float4 column0 = float4(1.0 - 2.0 * (y * y + z * z), 2.0 * (x * y + z * w),
                                  2.0 * (x * z - y * w), 0.0);
    const float4 column1 = float4(2.0 * (x * y - z * w), 1.0 - 2.0 * (x * x + z * z),
                                  2.0 * (y * z + x * w), 0.0);
    const float4 column2 = float4(2.0 * (x * z + y * w), 2.0 * (y * z - x * w),
                                  1.0 - 2.0 * (x * x + y * y), 0.0);
    const float4 conjugate = float4(-x, -y, -z, w);
    const float4 translation = 2.0 * skinQuatMultiply(dual, conjugate);
    return float4x4(column0, column1, column2, float4(translation.xyz, 1.0));
}

// Dual-quaternion blend of the four influences: sign-aligned sum, normalise, convert once.
float4x4 skinMatrix(uint4 joints, float4 weights) {
    const uint joint[4] = { joints.x, joints.y, joints.z, joints.w };
    float4 real = float4(0.0, 0.0, 0.0, 0.0);
    float4 dual = float4(0.0, 0.0, 0.0, 0.0);
    float4 reference = float4(0.0, 0.0, 0.0, 1.0);
    bool haveReference = false;
    [unroll] for (uint i = 0u; i < 4u; ++i) {
        const float weight = weights[i];
        if (weight == 0.0) {
            continue;
        }
        const float4 qReal = skinTexel(0u, joint[i]);
        const float4 qDual = skinTexel(1u, joint[i]);
        float sign = 1.0;
        if (!haveReference) {
            reference = qReal;
            haveReference = true;
        } else if (dot(qReal, reference) < 0.0) {
            sign = -1.0;
        }
        real += weight * sign * qReal;
        dual += weight * sign * qDual;
    }
    const float length = sqrt(dot(real, real));
    if (length < 1e-8) {
        return float4x4(1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0,
                        0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0);
    }
    real /= length;
    const float4 scaledDual = dual / length;
    dual = scaledDual - real * dot(real, scaledDual);
    return skinMatrixFromDualQuaternion(real, dual);
}

#else

// One joint's matrix from its four column texels.
float4x4 paletteMatrix(uint joint) {
    return float4x4(skinTexel(0u, joint), skinTexel(1u, joint), skinTexel(2u, joint),
                    skinTexel(3u, joint));
}

// Linear matrix blend of the four influences - the original skinned path, unchanged in value.
float4x4 skinMatrix(uint4 joints, float4 weights) {
    return paletteMatrix(joints.x) * weights.x
         + paletteMatrix(joints.y) * weights.y
         + paletteMatrix(joints.z) * weights.z
         + paletteMatrix(joints.w) * weights.w;
}

#endif

#endif // LOTTE_SKIN_COMMON_HLSL
