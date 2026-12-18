// Ray-casts the rotated stone cube and shades the hit, mirroring `renderCube`.
#include "icon_gpu_common.hlsl"

[[vk::binding(0, 3)]] StructuredBuffer<float4> frontFace : register(t0);
[[vk::binding(1, 3)]] StructuredBuffer<float4> topFace : register(t1);
[[vk::binding(2, 3)]] StructuredBuffer<float4> flankFace : register(t2);
[[vk::binding(3, 3)]] StructuredBuffer<IconCubeRaycastParams> settings : register(t3);
[[vk::binding(4, 3)]] RWStructuredBuffer<float4> cubeResult : register(u4);
[[vk::binding(5, 3)]] RWStructuredBuffer<float> cubeCoverage : register(u5);

float3 mulMat(float4 c0, float4 c1, float4 c2, float3 v) {
    return c0.xyz * v.x + c1.xyz * v.y + c2.xyz * v.z;
}

float component(float3 v, int index) {
    if (index == 0) return v.x;
    if (index == 1) return v.y;
    return v.z;
}

void sampleFace(StructuredBuffer<float4> face, int size, float2 texel, out float3 albedo,
                out float3 emissive, out float height, out float gloss) {
    const float x = clamp(texel.x, 0.0, float(size));
    const float y = clamp(texel.y, 0.0, float(size));
    const float localX = x - 0.5;
    const float localY = y - 0.5;
    const int x0 = int(floor(localX));
    const int y0 = int(floor(localY));
    const float tx = localX - float(x0);
    const float ty = localY - float(y0);
    const int ax0 = clamp(x0, 0, size - 1);
    const int ay0 = clamp(y0, 0, size - 1);
    const int ax1 = clamp(x0 + 1, 0, size - 1);
    const int ay1 = clamp(y0 + 1, 0, size - 1);
    const uint i00 = uint(ay0 * size + ax0) * 2u;
    const uint i10 = uint(ay0 * size + ax1) * 2u;
    const uint i01 = uint(ay1 * size + ax0) * 2u;
    const uint i11 = uint(ay1 * size + ax1) * 2u;
    const float4 a00 = face[i00];
    const float4 a10 = face[i10];
    const float4 a01 = face[i01];
    const float4 a11 = face[i11];
    const float4 b00 = face[i00 + 1u];
    const float4 b10 = face[i10 + 1u];
    const float4 b01 = face[i01 + 1u];
    const float4 b11 = face[i11 + 1u];
    albedo = lerp(lerp(a00.rgb, a10.rgb, tx), lerp(a01.rgb, a11.rgb, tx), ty);
    height = lerp(lerp(a00.a, a10.a, tx), lerp(a01.a, a11.a, tx), ty);
    emissive = lerp(lerp(b00.rgb, b10.rgb, tx), lerp(b01.rgb, b11.rgb, tx), ty);
    gloss = lerp(lerp(b00.a, b10.a, tx), lerp(b01.a, b11.a, tx), ty);
}

bool rayBox(float3 origin, float3 direction, out float hit, out int axis, out float sign) {
    float near = -1.0e30;
    float far = 1.0e30;
    int nearAxis = -1;
    float nearSign = 0.0;
    const float o[3] = { origin.x, origin.y, origin.z };
    const float d[3] = { direction.x, direction.y, direction.z };
    for (int componentIndex = 0; componentIndex < 3; ++componentIndex) {
        const float start = o[componentIndex];
        const float delta = d[componentIndex];
        if (abs(delta) < 1.0e-8) {
            if (abs(start) > 1.0) return false;
            continue;
        }
        float first = (-1.0 - start) / delta;
        float second = (1.0 - start) / delta;
        const float entrySign = delta > 0.0 ? -1.0 : 1.0;
        if (first > second) {
            const float temp = first;
            first = second;
            second = temp;
        }
        if (first > near) {
            near = first;
            nearAxis = componentIndex;
            nearSign = entrySign;
        }
        far = min(far, second);
        if (near > far) return false;
    }
    if (nearAxis < 0) return false;
    hit = near;
    axis = nearAxis;
    sign = nearSign;
    return true;
}

float sampleHeight(StructuredBuffer<float4> face, int size, float2 texel) {
    float3 albedo;
    float3 emissive;
    float height;
    float gloss;
    sampleFace(face, size, texel, albedo, emissive, height, gloss);
    return height;
}

float3 shadeCube(float3 samplePoint, int axis, float sign, IconCubeRaycastParams params) {
    const int faceSide = int(params.sizes.y);
    const int smallSide = int(params.sizes.z);
    const int along = (axis + 1) % 3;
    const int across = (axis + 2) % 3;
    const float u = component(samplePoint, along);
    const float v = component(samplePoint, across);
    const bool front = axis == 2 && sign > 0.0;
    const bool top = axis == 1;
    const int side = front ? faceSide : smallSide;
    const float texelX = (u + 1.0) * 0.5 * float(side);
    const float texelY = (1.0 - v) * 0.5 * float(side);
    float3 albedo;
    float3 emissive;
    float height;
    float gloss;
    if (front) sampleFace(frontFace, faceSide, float2(texelX, texelY), albedo, emissive, height, gloss);
    else if (top) sampleFace(topFace, smallSide, float2(texelX, texelY), albedo, emissive, height, gloss);
    else sampleFace(flankFace, smallSide, float2(texelX, texelY), albedo, emissive, height, gloss);
    float hU;
    float hV;
    if (front) {
        hU = (sampleHeight(frontFace, faceSide, float2(texelX + 1.0, texelY))
            - sampleHeight(frontFace, faceSide, float2(texelX - 1.0, texelY))) * float(side) * 0.25;
        hV = -(sampleHeight(frontFace, faceSide, float2(texelX, texelY + 1.0))
            - sampleHeight(frontFace, faceSide, float2(texelX, texelY - 1.0))) * float(side) * 0.25;
    } else if (top) {
        hU = (sampleHeight(topFace, smallSide, float2(texelX + 1.0, texelY))
            - sampleHeight(topFace, smallSide, float2(texelX - 1.0, texelY))) * float(side) * 0.25;
        hV = -(sampleHeight(topFace, smallSide, float2(texelX, texelY + 1.0))
            - sampleHeight(topFace, smallSide, float2(texelX, texelY - 1.0))) * float(side) * 0.25;
    } else {
        hU = (sampleHeight(flankFace, smallSide, float2(texelX + 1.0, texelY))
            - sampleHeight(flankFace, smallSide, float2(texelX - 1.0, texelY))) * float(side) * 0.25;
        hV = -(sampleHeight(flankFace, smallSide, float2(texelX, texelY + 1.0))
            - sampleHeight(flankFace, smallSide, float2(texelX, texelY - 1.0))) * float(side) * 0.25;
    }
    float normalArray[3] = { 0.0, 0.0, 0.0 };
    normalArray[axis] = sign;
    normalArray[along] = -hU;
    normalArray[across] = -hV;
    float3 colour = albedo;
    float bevelGlow = 0.0;
    const float edge = 1.0 - max(abs(u), abs(v));
    if (edge < params.light.w) {
        const float falloff = 1.0 - edge / max(params.light.w, 1.0e-4);
        const int tilted = abs(u) > abs(v) ? along : across;
        const float edgeSide = (tilted == along ? u : v) >= 0.0 ? 1.0 : -1.0;
        normalArray[tilted] += edgeSide * falloff * falloff * 1.25;
        colour *= 1.0 + 0.20 * falloff * falloff;
        bevelGlow = falloff * falloff;
    }
    const float3 normal = normalize(float3(normalArray[0], normalArray[1], normalArray[2]));
    const float3 cameraNormal = normalize(mulMat(params.rotation0, params.rotation1,
        params.rotation2, normal));
    const float nDotL = max(0.0, dot(cameraNormal, params.light.xyz));
    const float hemisphere = cameraNormal.y * 0.5 + 0.5;
    const float topDarken = (axis == 1 && sign > 0.0) ? 0.62 : 1.0;
    const float3 ambient = lerp(float3(0.50, 0.50, 0.58), float3(0.86, 0.90, 0.98), hemisphere);
    float3 lit = colour * ((ambient * 0.78 + float3(1.0, 0.97, 0.93) * (nDotL * 0.62))
        * topDarken);
    const float specular = pow(max(0.0, dot(cameraNormal, params.halfVector.xyz)), 38.0)
        * gloss * 0.85;
    lit += float3(specular, specular, specular) + emissive;
    const float fresnel = pow(1.0 - max(0.0, cameraNormal.z), 3.0);
    lit += params.paletteGlow.rgb * (params.halfVector.w * (0.30 * fresnel + 0.10 * bevelGlow));
    return max(lit, float3(0.0, 0.0, 0.0));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const IconCubeRaycastParams params = settings[0];
    const uint output = params.sizes.x;
    if (id.x >= output || id.y >= output) return;
    const uint index = id.y * output + id.x;
    const uint samples = max(1u, params.sizes.w);
    float3 sum = float3(0.0, 0.0, 0.0);
    int hits = 0;
    for (uint j = 0; j < samples; ++j) {
        for (uint i = 0; i < samples; ++i) {
            const float sampleX = float(id.x) + (float(i) + 0.5) / float(samples);
            const float sampleY = float(id.y) + (float(j) + 0.5) / float(samples);
            const float3 screen = float3((sampleX - 0.5 * float(output)) / params.camera.x
                + params.camera.y, -(sampleY - 0.5 * float(output)) / params.camera.x
                + params.camera.z, 10.0);
            const float3 origin = mulMat(params.inverse0, params.inverse1, params.inverse2, screen);
            float distance;
            float sign;
            int axis;
            if (!rayBox(origin, params.direction.xyz, distance, axis, sign)) continue;
            sum += shadeCube(origin + params.direction.xyz * distance, axis, sign, params);
            ++hits;
        }
    }
    const float invSamples = 1.0 / float(samples * samples);
    const float coverage = float(hits) * invSamples;
    cubeCoverage[index] = coverage;
    cubeResult[index] = float4(hits > 0 ? sum / float(hits) : float3(0.0, 0.0, 0.0), coverage);
}
