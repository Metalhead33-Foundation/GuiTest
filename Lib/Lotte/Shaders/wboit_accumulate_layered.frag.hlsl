// WBOIT emit, one pass per layer, layered variant: the same three terms as
// `wboit_accumulate.frag.hlsl` plus attachment 2 (`R16F`), the weighted depth moment the layered
// resolve divides by the weight sum for a layer's mean depth. The third output is the only
// difference between the two variants; the pass installs this one when it owns more than one
// layer. `Material::accumulateLayeredWeightedBlended` is the CPU twin.
#include "wboit_common.hlsl"

struct WboitAccumulateLayeredOutput {
    float4 accumulation : SV_Target0;
    float4 weightSum : SV_Target1;
    float4 depthMoment : SV_Target2;
};

WboitAccumulateLayeredOutput main(VsOutput input) {
    WboitFragment fragment;
    if (!wboitShade(input, fragment)) {
        discard;
    }
    WboitAccumulateLayeredOutput output;
    output.accumulation = float4(fragment.radiance * fragment.weightSum, fragment.coverage);
    output.weightSum = float4(fragment.weightSum, 0.0, 0.0, 0.0);
    output.depthMoment = float4(fragment.weightSum * fragment.depth, 0.0, 0.0, 0.0);
    return output;
}
