; The LLVM IR probe from `docs/graphics/SHADER_PROVENANCE.md` §5.5: the smallest
; function that carries the HLSL entry-point and thread-count attributes, so `llc`'s
; SPIR-V backend and `llvm-spirv` have something to lower.
; Both routes fail the Vulkan 1.0 check, for different reasons (module version 1.4,
; and the OpenCL `Kernel`/`Addresses` capabilities); the tests record both.
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024"
target triple = "spirv-unknown-vulkan1.0"

define void @main() #0 {
  ret void
}

attributes #0 = { "hlsl.numthreads"="64,1,1" "hlsl.shader"="compute" }
