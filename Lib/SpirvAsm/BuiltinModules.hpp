#ifndef SPIRV_BUILTINMODULES_HPP
#define SPIRV_BUILTINMODULES_HPP
/**
 * @file BuiltinModules.hpp
 * @brief The three modules of milestones (i)-(iii), assembled word by word.
 *
 * These are not shipped shaders and not a shader library: they are the proof that
 * this tree can emit Vulkan SPIR-V with no compiler, no text and no build step,
 * and they double as the smallest worked examples of the descriptor, interface and
 * constant conventions that later graph code generation has to reproduce.
 * Each function's body is annotated opcode by opcode; `spirv-dis` on the result
 * reads the same story back.
 *
 * See `docs/graphics/SPIRV_ASM.md` for the milestones and their done criteria.
 */
#include <cstdint>
#include <vector>

namespace Spirv {

/**
 * @brief Milestone (i): a compute shader that does nothing (`main` + `OpReturn`).
 *
 * Ten instructions: capability, memory model, entry point, local size, void and
 * function types, the function, its label, the return and the end. It exists to
 * prove the harness - a module `spirv-val` accepts and a device can be handed -
 * before any real shader logic is written.
 *
 * @return The module words (SPIR-V 1.0, `vulkan1.0` profile).
 */
[[nodiscard]] std::vector<std::uint32_t> minimalComputeModule();

/**
 * @brief Milestone (ii): a vertex shader reading positions from a storage buffer.
 *
 * The buffer path is the simplest descriptor route this tree has: one
 * `StorageBuffer` block at set 0 / binding 0, a runtime array of `vec2` at
 * `ArrayStride 8`, and the two built-ins a vertex stage needs
 * (`VertexIndex` in, `Position` out). No vertex attributes, no uniform buffer -
 * deliberately, so reflection has exactly one binding to report.
 *
 * @return The module words (SPIR-V 1.0, `vulkan1.0` profile).
 */
[[nodiscard]] std::vector<std::uint32_t> storageBufferVertexModule();

/**
 * @brief Milestone (iii): a fragment shader that writes a constant colour.
 *
 * A constant `vec4` (1.0, 0.5, 0.25, 1.0) built with `OpConstantComposite` and
 * stored into a `Location 0` output - the smallest fragment stage that is still
 * a real one: it has an execution mode, an output location and a value the
 * SPIR-V -> GLSL path has to keep.
 *
 * @return The module words (SPIR-V 1.0, `vulkan1.0` profile).
 */
[[nodiscard]] std::vector<std::uint32_t> constantColourFragmentModule();

}
#endif // SPIRV_BUILTINMODULES_HPP
