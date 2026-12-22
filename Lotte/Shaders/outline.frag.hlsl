// The selection-outline mask pass writes a constant "selected" value and nothing else.
//
// It is paired with the existing world/instanced vertex stages (`lambert.vert`,
// `lambert_instanced.vert`) so the mask pipeline reuses the scene's vertex layout and per-instance
// record; the fragment stage needs no interpolated inputs, only the rasterised coverage. The
// mask target's `r` channel is what `outline.comp.hlsl` reads (`OutlinePass::recordMask`).
float4 main() : SV_Target {
    return float4(1.0, 1.0, 1.0, 1.0);
}
