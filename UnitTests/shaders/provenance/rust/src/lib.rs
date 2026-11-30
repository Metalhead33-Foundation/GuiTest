//! The compute probe in Rust (rust-gpu): one SSBO at set 0, binding 0, incremented in place.
//!
//! The entry point is `main` with `#[spirv(compute(threads(64)))]`, the same workgroup size
//! as the HLSL, GLSL, WGSL and Slang probes. `descriptor_set`/`binding` are written the way
//! the engine binds: a flat slot that the HAL maps into set 0 (`KaldiOperation.hpp`).
//!
//! Two measured facts about this file (see `docs/graphics/SHADER_PROVENANCE.md` §5.6):
//!
//! - rust-gpu adds `SPV_KHR_vulkan_memory_model`, which requires **SPIR-V 1.3**, so the
//!   module cannot validate as Vulkan 1.0 even when the target says 1.1;
//! - asking for `spirv-unknown-vulkan1.0` fails outright: the `StorageBuffer` storage class
//!   needs `SPV_KHR_storage_buffer_storage_class`, and the codegen still adds the memory-model
//!   extension, which a 1.0 module may not have.
#![no_std]

use spirv_std::glam::UVec3;
use spirv_std::spirv;

#[spirv(compute(threads(64)))]
pub fn main(
    #[spirv(global_invocation_id)] id: UVec3,
    #[spirv(storage_buffer, descriptor_set = 0, binding = 0)] values: &mut [f32],
) {
    let index = id.x as usize;
    values[index] = values[index] + 1.0;
}
