// Shared Rec. 709 luminance: the GPU twin of `Elv::Util::rec709Luminance`.
#ifndef LOTTE_LUMINANCE_HLSL
#define LOTTE_LUMINANCE_HLSL

// Linear-RGB luminance, the quantity the bright pass, the AA edge tests, the bokeh Karis weight,
// the grain falloff and the exposure histogram all measure. `luminance.hlsl` is a plain include,
// not a manifest module: the manifest lists compiled stages, and this file has no entry point.
float rec709Luminance(float3 colour) {
    return dot(colour, float3(0.2126, 0.7152, 0.0722));
}

#endif // LOTTE_LUMINANCE_HLSL
