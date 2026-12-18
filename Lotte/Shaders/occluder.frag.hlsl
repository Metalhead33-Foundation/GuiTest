// Depth-only occluder pipeline still needs a fragment stage; the colour output is unused.
struct PsOutput {
    float4 colour : SV_Target0;
};

PsOutput main() {
    PsOutput output;
    output.colour = float4(0.0, 0.0, 0.0, 1.0);
    return output;
}
