// Triangle fragment stage: samples a texture with an explicit sampler.
//
// The group numbers are the Kaldi -> Vulkan mapping (see
// `KaldiVK/VkCommandExecutor.hpp`): group 0 holds sampled textures, group 1 holds
// samplers, both addressed by the portable slot number as the binding. Declaring
// them here keeps the shader assets and the backend contract in sync.
@group(0) @binding(0) var albedo: texture_2d<f32>;
@group(1) @binding(0) var albedoSampler: sampler;

@fragment
fn main(@builtin(position) position: vec4<f32>, @location(0) colour: vec3<f32>) -> @location(0) vec4<f32> {
    let texel = textureSample(albedo, albedoSampler, position.xy * 0.01);
    return vec4<f32>(colour, 1.0) * texel;
}
