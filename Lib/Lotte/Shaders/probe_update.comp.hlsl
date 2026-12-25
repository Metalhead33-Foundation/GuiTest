// Direct + diffuse multi-bounce irradiance probe update, mirroring
// `Gfx::updateProbeGrid`. The direct pass writes the output buffer; each bounce
// pass reads the ping-pong previous buffer and adds one six-neighbour average.
//
// A probe holds its L2 spherical-harmonic irradiance (`Material::ShIrradiance`,
// `Material/LteSphericalHarmonics.hpp`): `kShProbeFloat4s` `float4`s per probe, one per
// coefficient. The ambient term is the mean band, each light is a delta light projected with
// `kShIrradianceProjection` along the direction it arrives from, and a bounce averages the
// coefficients of the six neighbours.
#include "pbr_shading.hlsl"

struct ProbeUpdateBlock {
    float4 boundsMin;
    float4 boundsMax;
    uint4 counts; // x/y/z counts, w maxProbes
    float4 ambient; // rgb ambient irradiance
    float4 bounceAlbedo; // rgb diffuse reflectance, w reserved
    uint4 lightInfo; // x light count, y bounce iteration, z bounce count, w reserved
};

struct ProbeLight {
    float4 positionRange; // xyz position, w range
    float4 colourIntensity; // rgb colour, w intensity
    float4 directionKind; // xyz direction, w 1 spot / 0 point
    float4 cone; // x inner angle, y outer angle, z reserved, w legacy flag
};

[[vk::binding(0, 3)]] RWStructuredBuffer<float4> probes : register(u0);
[[vk::binding(1, 3)]] StructuredBuffer<ProbeUpdateBlock> settings : register(t1);
[[vk::binding(2, 3)]] StructuredBuffer<float4> previousProbes : register(t2);
[[vk::binding(3, 3)]] StructuredBuffer<ProbeLight> lights : register(t3);

static const float kPi = 3.141592653589793;

// The same inverse-square window and spot cone as `Material::incidentLight`;
// `cone.w > 0.5` keeps the legacy single-point `falloff * falloff` fill.
float3 probeLightRadiance(const ProbeLight light, float3 position) {
    const float3 offset = light.positionRange.xyz - position;
    const float distance = length(offset);
    if (distance <= 1e-6) {
        return float3(0.0, 0.0, 0.0);
    }
    const float range = light.positionRange.w;
    if (light.cone.w > 0.5) {
        const float falloff = saturate(1.0 - distance / max(range, 1e-4));
        return light.colourIntensity.rgb * (falloff * falloff);
    }
    float attenuation = 1.0 / max(distance * distance, 1e-4);
    if (range > 0.0) {
        if (distance >= range) {
            return float3(0.0, 0.0, 0.0);
        }
        const float ratio = distance / range;
        const float window = 1.0 - ratio * ratio * ratio * ratio;
        attenuation *= window * window;
    }
    float coneFactor = 1.0;
    if (light.directionKind.w > 0.5) {
        const float3 direction = offset / distance;
        const float cosine = dot(normalize(light.directionKind.xyz), -direction);
        const float outer = cos(clamp(light.cone.y, 0.0, kPi));
        const float inner = cos(clamp(light.cone.x, 0.0, light.cone.y));
        if (cosine <= outer) {
            coneFactor = 0.0;
        } else if (cosine >= inner) {
            coneFactor = 1.0;
        } else {
            const float t = (cosine - outer) / max(inner - outer, 1e-6);
            coneFactor = t * t * (3.0 - 2.0 * t);
        }
    }
    return light.colourIntensity.rgb
        * (light.colourIntensity.w * attenuation * coneFactor);
}

// `Material::ShIrradiance::addDirectionalLight`: a delta light of `radiance` arriving from
// `direction` adds `kShIrradianceProjection[i] * radiance * B_i(direction)` to coefficient `i`.
void addDirectionalLight(inout float3 sh[9], float3 direction, float3 radiance) {
    const float lengthSquared = dot(direction, direction);
    if (!(lengthSquared > 1e-12)) {
        sh[0] += radiance * kShIrradianceProjection[0];
        return;
    }
    const ShIrradianceBasis basis = shIrradianceBasis(direction / sqrt(lengthSquared));
    [unroll] for (uint index = 0u; index < 9u; ++index) {
        sh[index] += radiance
            * (kShIrradianceProjection[index] * shIrradianceBasisTerm(basis, index));
    }
}

uint probeIndex(uint x, uint y, uint z, uint cx, uint cy) {
    return (z * cy + y) * cx + x;
}

float3 neighbourAverage(uint x, uint y, uint z, uint cx, uint cy, uint cz, uint coefficient) {
    float3 sum = float3(0.0, 0.0, 0.0);
    uint neighbours = 0u;
    if (x > 0u) {
        sum += previousProbes[probeIndex(x - 1u, y, z, cx, cy) * kShProbeFloat4s + coefficient].rgb;
        ++neighbours;
    }
    if (x + 1u < cx) {
        sum += previousProbes[probeIndex(x + 1u, y, z, cx, cy) * kShProbeFloat4s + coefficient].rgb;
        ++neighbours;
    }
    if (y > 0u) {
        sum += previousProbes[probeIndex(x, y - 1u, z, cx, cy) * kShProbeFloat4s + coefficient].rgb;
        ++neighbours;
    }
    if (y + 1u < cy) {
        sum += previousProbes[probeIndex(x, y + 1u, z, cx, cy) * kShProbeFloat4s + coefficient].rgb;
        ++neighbours;
    }
    if (z > 0u) {
        sum += previousProbes[probeIndex(x, y, z - 1u, cx, cy) * kShProbeFloat4s + coefficient].rgb;
        ++neighbours;
    }
    if (z + 1u < cz) {
        sum += previousProbes[probeIndex(x, y, z + 1u, cx, cy) * kShProbeFloat4s + coefficient].rgb;
        ++neighbours;
    }
    return neighbours > 0u ? sum / float(neighbours) : float3(0.0, 0.0, 0.0);
}

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const ProbeUpdateBlock block = settings[0];
    const uint maxProbes = block.counts.w;
    if (id.x >= maxProbes) {
        return;
    }
    const uint cx = max(block.counts.x, 1u);
    const uint cy = max(block.counts.y, 1u);
    const uint cz = max(block.counts.z, 1u);
    const uint total = cx * cy * cz;
    if (id.x >= total) {
        return;
    }
    const uint x = id.x % cx;
    const uint y = (id.x / cx) % cy;
    const uint z = id.x / (cx * cy);
    const float3 extent = block.boundsMax.xyz - block.boundsMin.xyz;
    const float3 coordinate = float3(
        cx > 1u ? float(x) / float(cx - 1u) : 0.0,
        cy > 1u ? float(y) / float(cy - 1u) : 0.0,
        cz > 1u ? float(z) / float(cz - 1u) : 0.0);
    const float3 position = block.boundsMin.xyz + extent * coordinate;
    // The direct field: the ambient term is the mean band (coefficient 0) and each light is a
    // delta light along the direction from the probe.
    float3 sh[9];
    [unroll] for (uint index = 0u; index < 9u; ++index) {
        sh[index] = float3(0.0, 0.0, 0.0);
    }
    sh[0] = block.ambient.rgb;
    const uint lightCount = block.lightInfo.x;
    for (uint index = 0u; index < lightCount; ++index) {
        addDirectionalLight(sh, lights[index].positionRange.xyz - position,
            probeLightRadiance(lights[index], position));
    }
    if (block.lightInfo.y > 0u) {
        [unroll] for (uint index = 0u; index < 9u; ++index) {
            sh[index] += block.bounceAlbedo.rgb
                * neighbourAverage(x, y, z, cx, cy, cz, index);
        }
    }
    [unroll] for (uint index = 0u; index < 9u; ++index) {
        probes[id.x * kShProbeFloat4s + index] = float4(sh[index], 1.0);
    }
}
