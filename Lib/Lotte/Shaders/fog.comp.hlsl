// Bounded fullscreen volumetric fog, integrating the cluster-grid 3D fog volume along one
// view ray. The CPU twin is `Lotte::Gfx::integrateFroxelVolume`.
[[vk::binding(0, 0)]] Texture2D<float4> sceneColour : register(t0);
[[vk::binding(1, 0)]] Texture2D<float> sceneDepth : register(t1);
[[vk::binding(2, 0)]] Texture3D<float4> volumeTexture : register(t2);
[[vk::binding(0, 1)]] SamplerState fogSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer FogConstants : register(b0) {
    column_major float4x4 inverseViewProjection;
    float4 cameraPosition;
    float4 parameters;    // x density, y anisotropy, z max distance
    float4 scattering;    // rgb
    float4 lightDirection; // xyz
    float4 lightColour;   // rgb
    float4 texelSize;     // x/y one texel, z y-flip flag
    uint4 froxelGrid;     // x/y/z volume dimensions, w reserved
    float4 sliceDepth;    // x near plane, y far plane, z logarithmic flag
};

[[vk::binding(0, 4)]] RWTexture2D<float4> destinationImage : register(u0);

float henyeyGreenstein(float cosTheta, float anisotropy) {
    const float g = clamp(anisotropy, -0.99, 0.99);
    const float denominator = 1.0 + g * g - 2.0 * g * cosTheta;
    return (1.0 - g * g) / (4.0 * 3.141592653589793 * denominator * sqrt(max(denominator, 1e-5)));
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const uint2 targetSize = uint2(round(1.0 / max(texelSize.xy, float2(1e-6, 1e-6))));
    if (pixel.x >= targetSize.x || pixel.y >= targetSize.y) {
        return;
    }
    const float2 uv0 = float2((pixel.x + 0.5) * texelSize.x, 1.0 - (pixel.y + 0.5) * texelSize.y);
    // `texelSize.z` is the y-up flag: on a y-down backend the fullscreen triangle's attribute uv
    // counts up from the bottom and has to be flipped into the top-left uv the world
    // reconstruction below assumes. The texel read then flips the other way round.
    const float2 topLeftUv = texelSize.z > 0.5 ? uv0 : float2(uv0.x, 1.0 - uv0.y);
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
    const float maxDistance = max(parameters.z, 0.0);
    const float distance = clamp(rawDistance, 0.0, maxDistance);
    const float3 viewDirection = rawDistance > 1e-5 ? toPoint / rawDistance
        : float3(0.0, 0.0, -1.0);
    float totalTransmittance = 1.0;
    float3 totalInscatter = float3(0.0, 0.0, 0.0);
    if (maxDistance > 1e-6 && froxelGrid.z > 0u) {
        // Slice coordinate: linear over `maxDistance`, or the cluster grid's `n (f/n)^(k/z)`
        // ladder over its planes when `sliceDepth.z > 0.5`. A ray shorter than the near plane
        // lands on coordinate 0, which integrates no slices.
        float sliceCoordinate = distance / maxDistance * float(froxelGrid.z);
        if (sliceDepth.z > 0.5 && sliceDepth.x > 0.0 && sliceDepth.y > sliceDepth.x) {
            const float clamped = clamp(distance, sliceDepth.x, sliceDepth.y);
            const float logRatio = log(sliceDepth.y / sliceDepth.x);
            if (logRatio > 1e-6) {
                sliceCoordinate = float(froxelGrid.z) * log(clamped / sliceDepth.x) / logRatio;
            }
        }
        const float2 uv = clamp(topLeftUv, float2(0.0, 0.0), float2(1.0, 1.0));
        [loop] for (uint z = 0u; z < froxelGrid.z; ++z) {
            const float weight = saturate(sliceCoordinate - float(z));
            if (weight <= 0.0) {
                break;
            }
            const float zCenter = (float(z) + 0.5) / float(max(froxelGrid.z, 1u));
            const float4 cell = volumeTexture.SampleLevel(fogSampler,
                float3(uv.x, uv.y, zCenter), 0.0);
            const float cellTransmittance = max(cell.a, 1e-6);
            const float3 cellInscatter = cell.rgb;
            float stepTransmittance = cellTransmittance;
            float3 stepInscatter = cellInscatter;
            if (weight < 0.9999) {
                stepTransmittance = exp(log(cellTransmittance) * weight);
                const float denominator = 1.0 - cellTransmittance;
                stepInscatter = denominator > 1e-6
                    ? cellInscatter * (1.0 - stepTransmittance) / denominator
                    : cellInscatter * weight;
            }
            totalInscatter += totalTransmittance * stepInscatter;
            totalTransmittance *= stepTransmittance;
        }
    }
    const float3 lightDir = normalize(lightDirection.xyz);
    const float phase = henyeyGreenstein(dot(viewDirection, lightDir), parameters.y);
    destinationImage[pixel] = float4(colour * totalTransmittance + totalInscatter * phase, 1.0);
}
