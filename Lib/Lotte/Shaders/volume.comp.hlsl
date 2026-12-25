// Box-bounded homogeneous volume composite. The CPU twin is `Lotte::Gfx::integrateVolume` /
// `Lotte::Gfx::volumeSegment` (`GFX/LteVolume.hpp`): every pixel's view ray is intersected with
// the volume's axis-aligned box, the segment inside the box (never past the scene depth) is
// integrated in closed form - transmittance `exp(-density * length)` and
// `scene * T + emission * (1 - T)` - and written into the destination image.
[[vk::binding(0, 0)]] Texture2D<float4> sceneColour : register(t0);
[[vk::binding(1, 0)]] Texture2D<float> sceneDepth : register(t1);
[[vk::binding(0, 1)]] SamplerState volumeSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer VolumeConstants : register(b0) {
    column_major float4x4 inverseViewProjection;
    float4 cameraPosition; // xyz camera, w reserved
    float4 volumeMin;      // xyz box minimum, w extinction (density)
    float4 volumeMax;      // xyz box maximum, w reserved
    float4 emission;       // rgb in-scatter colour, w reserved
    float4 texelSize;      // x/y one texel, z y-flip flag, w reserved
};

[[vk::binding(0, 4)]] RWTexture2D<float4> destinationImage : register(u0);

// Slab test: the entry/exit distances of the ray through the box, `tNear > tFar` on a miss.
// The same rule `Elv::Util::intersects` applies on the CPU (`1/0 = inf` and the min/max of
// infinities resolve the parallel-axis case without a special branch).
float2 slabSegment(float3 origin, float3 direction, float3 boxMin, float3 boxMax) {
    const float3 inverse = 1.0 / direction;
    const float3 first = (boxMin - origin) * inverse;
    const float3 second = (boxMax - origin) * inverse;
    const float3 near = min(first, second);
    const float3 far = max(first, second);
    const float tNear = max(max(near.x, near.y), near.z);
    const float tFar = min(min(far.x, far.y), far.z);
    return float2(tNear, tFar);
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const uint2 targetSize = uint2(round(1.0 / max(texelSize.xy, float2(1e-6, 1e-6))));
    if (pixel.x >= targetSize.x || pixel.y >= targetSize.y) {
        return;
    }
    const float2 uv0 = float2((pixel.x + 0.5) * texelSize.x, 1.0 - (pixel.y + 0.5) * texelSize.y);
    // `texelSize.z` is the y-up flag: the same convention `fog.comp.hlsl` uses, so the world
    // reconstruction below assumes a top-left uv and the reads flip the other way round.
    const float2 topLeftUv = texelSize.z > 0.5 ? uv0 : float2(uv0.x, 1.0 - uv0.y);
    const float2 sampleUv = texelSize.z > 0.5
        ? float2(topLeftUv.x, 1.0 - topLeftUv.y) : topLeftUv;
    const float3 colour = sceneColour.SampleLevel(volumeSampler, sampleUv, 0).rgb;
    const float depth = sceneDepth.SampleLevel(volumeSampler, sampleUv, 0);
    const float2 ndc = float2(topLeftUv.x * 2.0 - 1.0, 1.0 - topLeftUv.y * 2.0);
    const float4 clip = float4(ndc, depth, 1.0);
    const float4 world = mul(inverseViewProjection, clip);
    const float3 worldPosition = world.xyz / max(world.w, 1e-6);
    const float3 toPoint = worldPosition - cameraPosition.xyz;
    const float fragmentDistance = length(toPoint);
    float3 result = colour;
    if (fragmentDistance > 1e-5 && volumeMin.w > 0.0) {
        const float3 direction = toPoint / fragmentDistance;
        const float2 span = slabSegment(cameraPosition.xyz, direction, volumeMin.xyz,
            volumeMax.xyz);
        const float tNear = max(span.x, 0.0);
        const float tFar = min(span.y, fragmentDistance);
        if (tFar > tNear) {
            const float length = tFar - tNear;
            const float transmittance = exp(-volumeMin.w * length);
            result = colour * transmittance + emission.rgb * (1.0 - transmittance);
        }
    }
    destinationImage[pixel] = float4(result, 1.0);
}
