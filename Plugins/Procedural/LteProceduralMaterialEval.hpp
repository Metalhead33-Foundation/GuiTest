#ifndef LTEPROCEDURALMATERIALEVAL_HPP
#define LTEPROCEDURALMATERIALEVAL_HPP
/**
 * @file LteProceduralMaterialEval.hpp
 * @brief CPU evaluation of a packed procedural-material block: the recipe half of
 *        @ref Lotte::Procedural::ProceduralMaterialParams.
 *
 * `Lotte::Procedural::ProceduralMaterialParams` (`Lotte/Procedural/LteMaterialGpu.hpp`) is the
 * 144-byte block `procedural_material.comp.hlsl` reads, and the passes that upload it stay in
 * Lotte. This header is the other half: the packers that turn a library style into that block,
 * the reconstruction of the CPU `SurfaceMaterial` the block names (`makeProceduralMaterial`),
 * and the CPU references the tests pin (`evaluateProceduralMaterial`,
 * `generateProceduralSamples`, `bakeSurfaceMaterial`, the terrain pair).
 *
 * Every function here needs the recipe library (`LteMaterialLibrary.hpp`), which is why they
 * live in this plugin rather than in Lotte: a recipe has one CPU implementation and one HLSL
 * transcription (`procedural_material_eval.hlsl`), and both belong to the plugin's side of the
 * seam.
 */
#include <Procedural/ProceduralLib.hpp>
#include <Procedural/LteMaterialLibrary.hpp>
#include <Lotte/Procedural/LteMaterialGpu.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <span>
#include <vector>

namespace Lotte {
namespace Procedural {

/** @brief Packs each library family into the shared compute block. */
[[nodiscard]] MH_PROCEDURAL_API ProceduralMaterialParams proceduralParams(const WoodStyle& style);
[[nodiscard]] MH_PROCEDURAL_API ProceduralMaterialParams proceduralParams(const MarbleStyle& style);
[[nodiscard]] MH_PROCEDURAL_API ProceduralMaterialParams proceduralParams(const GraniteStyle& style);
[[nodiscard]] MH_PROCEDURAL_API ProceduralMaterialParams proceduralParams(const MetalStyle& style);
[[nodiscard]] MH_PROCEDURAL_API ProceduralMaterialParams proceduralParams(const BrickStyle& style);
[[nodiscard]] MH_PROCEDURAL_API ProceduralMaterialParams proceduralParamsForSand(std::uint32_t seed,
		float rippleScale = 1.0f);
[[nodiscard]] MH_PROCEDURAL_API ProceduralMaterialParams proceduralParamsForSnow(std::uint32_t seed);
[[nodiscard]] MH_PROCEDURAL_API ProceduralMaterialParams proceduralParamsForDirt(std::uint32_t seed);
[[nodiscard]] MH_PROCEDURAL_API ProceduralMaterialParams proceduralParamsForWater(std::uint32_t seed,
		float rippleScale = 1.0f);
[[nodiscard]] MH_PROCEDURAL_API ProceduralMaterialParams proceduralParamsForCloud(std::uint32_t seed,
		float density = 0.5f);
[[nodiscard]] MH_PROCEDURAL_API ProceduralMaterialParams proceduralParamsForGalaxy(std::uint32_t seed,
		float bandAngle = 0.6f);

/** @brief Sets the output grid extents on an already packed block. */
[[nodiscard]] MH_PROCEDURAL_API ProceduralMaterialParams withExtent(ProceduralMaterialParams params,
		std::uint32_t width, std::uint32_t height) noexcept;

/** @brief Reconstructs the CPU `SurfaceMaterial` represented by a packed block. */
[[nodiscard]] MH_PROCEDURAL_API SurfaceMaterial makeProceduralMaterial(
		const ProceduralMaterialParams& params);

/**
 * @brief Evaluates the CPU reference for one packed block at a pixel position.
 *
 * The shader reads `params.params3.x` as the signed distance for edge-gated recipes; the CPU
 * helper takes it explicitly so a test can probe several distances without repacking.
 */
[[nodiscard]] MH_PROCEDURAL_API MaterialSample evaluateProceduralMaterial(
		const ProceduralMaterialParams& params, glm::fvec2 position,
		float signedDistance = 0.0f);

/** @brief Packs a CPU sample into the two-`float4` compute contract. */
[[nodiscard]] MH_PROCEDURAL_API ProceduralSample packProceduralSample(
		const MaterialSample& sample) noexcept;
/** @brief Unpacks a two-`float4` compute sample back into the CPU record. */
[[nodiscard]] MH_PROCEDURAL_API MaterialSample unpackProceduralSample(
		const ProceduralSample& sample) noexcept;

/** @brief Generates the CPU reference image for the block's width and height. */
[[nodiscard]] MH_PROCEDURAL_API std::vector<ProceduralSample> generateProceduralSamples(
		const ProceduralMaterialParams& params);

/**
 * @brief Bakes an arbitrary CPU `SurfaceMaterial` callback into the compute sample contract.
 *
 * This is the pre-bake path for custom callbacks that do not have a packed recipe block:
 * evaluate the callback at each pixel centre `(x + 0.5, y + 0.5)` and upload the resulting
 * `ProceduralSample` rows to a storage buffer for `ProceduralMaterialTextures::recordPack`.
 */
[[nodiscard]] MH_PROCEDURAL_API std::vector<ProceduralSample> bakeSurfaceMaterial(
		const SurfaceMaterial& material, std::uint32_t width, std::uint32_t height,
		float signedDistance = 0.0f);

/** @brief CPU reference for one terrain pixel; matches the compute blend rule. */
[[nodiscard]] MH_PROCEDURAL_API ProceduralSample evaluateTerrainPixel(const TerrainGpuParams& params,
		float height, glm::fvec2 position);

/** @brief Generates a terrain sample image from a caller-owned elevation field. */
[[nodiscard]] MH_PROCEDURAL_API std::vector<ProceduralSample> generateTerrainSamples(
		const TerrainGpuParams& params, std::span<const float> elevation,
		std::uint32_t width, std::uint32_t height);

} // namespace Procedural
} // namespace Lotte

#endif // LTEPROCEDURALMATERIALEVAL_HPP
