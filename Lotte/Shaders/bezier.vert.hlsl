// Bezier control-point vertex stage: passes one control point to the hull shader.
struct VsInput {
    float3 position : POSITION;
};

struct VsOutput {
    float3 position : POSITION;
};

VsOutput main(VsInput input) {
    VsOutput output;
    output.position = input.position;
    return output;
}
