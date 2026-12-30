#ifndef SPIRV_GRAPH_CODEGEN_HPP
#define SPIRV_GRAPH_CODEGEN_HPP
/**
 * @file CodeGen.hpp
 * @brief Graph flattening, topology hashing and pure-SSA Vulkan 1.0 SPIR-V emission.
 *
 * Milestone (v) of `docs/graphics/SPIRV_ASM.md`: lowers a validated `Graph`
 * (including arbitrarily nested `CompositeNodeDef` groups) into a standalone
 * Vulkan 1.0 SPIR-V binary with zero shading-language compiler involved.
 *
 * Key guarantees:
 *
 *  - **Dead-node pruning.** Only nodes reachable from the sink (`Output` or
 *    `SurfaceOutput`) are emitted; unreachable `TextureInput`, `UniformParam`
 *    and `Time` nodes consume no descriptor bindings and no instructions.
 *  - **Tight descriptor allocation.** Live `TextureInput` nodes receive
 *    sequential texture/sampler bindings starting at
 *    `CodeGenOptions::firstTextureSlot`, matching Lotte's separate-texture /
 *    separate-sampler descriptor set layout (sets 0/1/2 by default).
 *  - **No `spv::` types in this header.** Keeping `spirv.hpp11` private to
 *    `CodeGen.cpp` avoids enum-class collisions with SPIRV-Cross's unscoped
 *    `spirv.hpp` in callers that inspect the emitted binary.
 */
#include "Graph.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace Spirv::Graph {

/** @brief Descriptor-set and binding layout settings for `generate()`. */
struct CodeGenOptions {
	/** @brief The stage to emit (`Stage::Fragment` or `Stage::Vertex`). */
	Stage stage = Stage::Fragment;
	/** @brief Descriptor set for sampled `Texture2D` image bindings (Lotte default: 0). */
	std::uint32_t textureDescriptorSet = 0;
	/** @brief Descriptor set for paired `Sampler` bindings (Lotte default: 1). */
	std::uint32_t samplerDescriptorSet = 1;
	/** @brief Descriptor set for generated uniform buffers (Lotte default: 2). */
	std::uint32_t uniformDescriptorSet = 2;
	/** @brief First binding index assigned to live `TextureInput` resources. */
	std::uint32_t firstTextureSlot = 0;
	/** @brief Descriptor set for read-only `StorageBufferInput` bindings (Lotte default: 3). */
	std::uint32_t storageBufferDescriptorSet = 3;
	/** @brief First binding index assigned to live `StorageBufferInput` resources. */
	std::uint32_t firstStorageBufferSlot = 0;
	/** @brief Binding index for `GraphFrameUniforms` when `Time` is reachable. */
	std::uint32_t frameUniformBinding = 0;
	/** @brief Binding index for `GraphMaterialUniforms` when `UniformParam` is reachable. */
	std::uint32_t materialUniformBinding = 1;
	/** @brief Binding index for `VertexFrameUniforms` (`b0`: `viewProjection` at offset 0). */
	std::uint32_t vertexFrameUniformBinding = 0;
	/** @brief Binding index for `VertexObjectUniforms` (`b4`: `model` + `tint`). */
	std::uint32_t vertexObjectUniformBinding = 4;
};

/** @brief Reflection record for one live `TextureInput` resource. */
struct GeneratedTextureBinding {
	std::uint32_t paramIndex = 0;     ///< Logical parameter index from `Node::parameters[0]`.
	std::uint32_t set = 0;            ///< Image descriptor set.
	std::uint32_t textureBinding = 0; ///< Image binding index.
	std::uint32_t samplerSet = 1;     ///< Paired sampler descriptor set.
	std::uint32_t samplerBinding = 0; ///< Paired sampler binding index.
	PortType resourceType = PortType::Texture2D; ///< `Texture2D`, `TextureCube` or `Texture2DArray`.

	/** @brief Member-wise equality. */
	bool operator==(const GeneratedTextureBinding&) const = default;
};

/** @brief Reflection record for one live read-only `StorageBufferInput` resource. */
struct GeneratedStorageBufferBinding {
	std::uint32_t paramIndex = 0;    ///< Logical parameter index from `Node::parameters[0]`.
	std::uint32_t set = 3;           ///< Descriptor set holding the SSBO.
	std::uint32_t binding = 0;       ///< Binding index inside @ref set.
	std::uint32_t elementStride = 16; ///< Stride in bytes (`16` for `vec4[]`, `4` for `uint[]`).
	bool isUint = false;             ///< True when elements are `uint32_t` (read as `float`).

	/** @brief Member-wise equality. */
	bool operator==(const GeneratedStorageBufferBinding&) const = default;
};

/** @brief Reflection record for one live `UniformParam` slot inside `GraphMaterialUniforms`. */
struct GeneratedUniformBinding {
	std::uint32_t paramIndex = 0;     ///< Logical parameter index from `Node::parameters[0]`.
	std::uint32_t offsetBytes = 0;    ///< Byte offset inside the uniform buffer (16-byte stride).
	std::vector<float> defaultValue;  ///< Four-float default value from `Node::parameters[1..4]`.

	/** @brief Member-wise equality. */
	bool operator==(const GeneratedUniformBinding&) const = default;
};

/**
 * @brief Complete host-facing reflection of a generated SPIR-V module.
 *
 * Describes exactly which stage inputs, descriptor bindings, uniform buffer
 * bytes and fragment outputs the generated binary actually references.
 */
struct GeneratedLayout {
	Stage stage = Stage::Fragment;                 ///< Shader stage this binary implements.
	std::vector<GeneratedTextureBinding> textures; ///< Live texture/sampler bindings in slot order.
	std::vector<GeneratedStorageBufferBinding> storageBuffers; ///< Live read-only SSBO bindings in slot order.
	std::vector<GeneratedUniformBinding> uniforms; ///< Live material uniform slots in offset order.
	std::vector<std::uint32_t> stageInputLocations; ///< Emitted stage input `@location`s (sorted).
	std::vector<std::uint32_t> stageOutputLocations; ///< Emitted stage output `@location`s (sorted).
	std::uint64_t topologyHash = 0;                ///< Cache key invariant to `UniformParam` defaults.
	std::uint32_t uniformDescriptorSet = 2;        ///< Descriptor set holding generated UBOs.
	std::uint32_t frameUniformBinding = 0;         ///< Binding of `GraphFrameUniforms` (`Time`).
	std::uint32_t materialUniformBinding = 1;      ///< Binding of `GraphMaterialUniforms`.
	std::uint32_t vertexFrameUniformBinding = 0;   ///< Binding of `VertexFrameUniforms` (`b0`).
	std::uint32_t vertexObjectUniformBinding = 4;  ///< Binding of `VertexObjectUniforms` (`b4`).
	bool usesEarlyFragmentTests = false;           ///< True when fragment emits no `OpKill`.
	bool usesFrameUniforms = false;                ///< True when `GraphFrameUniforms` (`Time`) is bound.
	bool usesVertexFrameUniforms = false;          ///< True when `VertexFrameUniforms` (`b0`) is bound.
	bool usesVertexObjectUniforms = false;         ///< True when `VertexObjectUniforms` (`b4`) is bound.
	bool usesForwardFrameUniforms = false;         ///< True when fragment `FrameLighting` binds `b0`.
	std::uint32_t materialUniformBytes = 0;        ///< Byte size of `GraphMaterialUniforms` (0 if unused).
	std::uint32_t outputAttachmentCount = 0;       ///< 1 for `Output`, 4 for `SurfaceOutput`, 0 for vertex.
};

/** @brief The outcome of a generation attempt: words + reflected layout, or a diagnostic. */
struct CodeGenResult {
	bool ok = false;                  ///< True only if @ref words holds a complete module.
	std::vector<std::uint32_t> words; ///< The SPIR-V 1.0 module words, when @ref ok.
	GeneratedLayout layout;           ///< Reflected interface and bindings, when @ref ok.
	std::string diagnostic;           ///< Why it failed; empty on success.
};

/**
 * @brief Expands composite groups inline, prunes dead nodes and topologically sorts.
 * @param graph Input graph (may contain nested `CompositeNodeDef` groups).
 * @param outFlat Receives the flattened, pruned, topologically sorted DAG with no groups.
 * @param error Optional diagnostic text on failure.
 * @return True on success; false if validation fails, groups recurse, or no unique sink exists.
 */
[[nodiscard]] bool flattenGraph(const Graph& graph, Graph& outFlat, std::string* error = nullptr);

/**
 * @brief Computes a 64-bit FNV-1a cache key for the graph's compiled topology.
 *
 * Ignores `UniformParam` default values (`parameters[1..4]`), so two materials
 * that share the same graph structure and parameter indices reuse the same
 * compiled SPIR-V binary.
 *
 * @param graph Input graph.
 * @param options Layout options that affect descriptor sets or bindings.
 * @return Deterministic 64-bit topology hash.
 */
[[nodiscard]] std::uint64_t computeTopologyHash(const Graph& graph,
		const CodeGenOptions& options = {});

/**
 * @brief Lowers a validated graph to a Vulkan 1.0 SPIR-V fragment or vertex module.
 * @param graph The graph to lower; validated and flattened before emission.
 * @param options Stage, descriptor set and binding layout options.
 * @return Emitted SPIR-V words and reflected @ref GeneratedLayout on success, or a diagnostic.
 */
[[nodiscard]] CodeGenResult generate(const Graph& graph, const CodeGenOptions& options = {});

}
#endif // SPIRV_GRAPH_CODEGEN_HPP
