// Exact separable Euclidean distance transform matching `deepDistance()` (one thread per line).
#include "icon_gpu_common.hlsl"

[[vk::binding(0, 3)]] StructuredBuffer<float2> field : register(t0);
[[vk::binding(1, 3)]] StructuredBuffer<float> source : register(t1);
[[vk::binding(2, 3)]] RWStructuredBuffer<float> destination : register(u2);
[[vk::binding(3, 3)]] RWStructuredBuffer<float> deep : register(u3);
[[vk::binding(4, 3)]] StructuredBuffer<IconEdtParams> settings : register(t4);

void edt1D(const int count, const int index, const int stride) {
    // Felzenszwalb-Huttenlocher in one thread; arrays are sized to the largest icon extent.
    float hull[512];
    float boundaries[513];
    int level = 0;
    hull[0] = 0.0;
    boundaries[0] = -1.0e30;
    boundaries[1] = 1.0e30;
    for (int q = 1; q < count; ++q) {
        float crossing = 0.0;
        while (true) {
            const float h = hull[level];
            const float fq = source[uint(index + q * stride)];
            const float fh = source[uint(index + int(h) * stride)];
            crossing = ((fq + float(q * q)) - (fh + h * h)) / (2.0 * (float(q) - h));
            if (level > 0 && crossing <= boundaries[level]) {
                --level;
            } else {
                break;
            }
        }
        ++level;
        hull[level] = float(q);
        boundaries[level] = crossing;
        boundaries[level + 1] = 1.0e30;
    }
    level = 0;
    for (int q = 0; q < count; ++q) {
        while (boundaries[level + 1] < float(q)) ++level;
        const float delta = float(q) - hull[level];
        destination[uint(index + q * stride)] = delta * delta + source[uint(index + int(hull[level]) * stride)];
    }
}

[numthreads(1, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const IconEdtParams params = settings[0];
    const int width = int(params.size.x);
    const int height = int(params.size.y);
    const uint mode = params.size.z;
    if (mode == 0u) {
        for (uint y = 0; y < uint(height); ++y) {
            for (uint x = 0; x < uint(width); ++x) {
                const uint index = y * params.size.x + x;
                destination[index] = field[index].x > 0.0 ? 1.0e20 : 0.0;
            }
        }
        return;
    }
    if (mode == 1u) {
        const int rowIndex = int(id.x);
        if (rowIndex < height) edt1D(width, rowIndex * width, 1);
        return;
    }
    if (mode == 2u) {
        const int rowIndex = int(id.x);
        if (rowIndex < width) edt1D(height, rowIndex, width);
        return;
    }
    const float limit = params.limit.x;
    for (uint y = 0; y < uint(height); ++y) {
        for (uint x = 0; x < uint(width); ++x) {
            const uint index = y * params.size.x + x;
            const float smooth = field[index].y;
            if (smooth < limit) {
                deep[index] = smooth;
            } else {
                const float value = max(limit, sqrt(min(source[index], 1.0e8)) - 0.5);
                deep[index] = value;
            }
        }
    }
}
