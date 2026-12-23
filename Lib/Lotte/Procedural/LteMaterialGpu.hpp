#ifndef LTEMATERIALGPU_HPP
#define LTEMATERIALGPU_HPP
/**
 * @file LteMaterialGpu.hpp
 * @brief Compute-shader translation of the procedural material library, its packed parameter
 *        block and its CPU reference.
 *
 * The recipes remain the `SurfaceMaterial` functions in `LteMaterialLibrary.hpp`; this seam
 * packs one recipe into the fixed block `procedural_material.comp.hlsl` reads and records the
 * per-pixel compute dispatch. `evaluateProceduralMaterial` reconstructs the CPU material from
 * the same block, so a recipe has one CPU implementation and one HLSL transcription rather
 * than two CPU implementations.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/Procedural/LteMaterialLibrary.hpp>
#include <Lotte/Procedural/LteSurfaceCanvas.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Procedural {

/** @brief Material ids shared by the packed block and the compute shader. */
enum class ProceduralRecipe : std::uint32_t {
	Wood = 0u,
	Marble = 1u,
	Granite = 2u,
	BrushedMetal = 3u,
	Brick = 4u,
	Sand = 5u,
	Snow = 6u,
	Dirt = 7u,
	Water = 8u,
	Cloud = 9u,
	Galaxy = 10u
};

/** @brief One texture generation request; field packing mirrors `ProceduralMaterialBlock`. */
struct ProceduralMaterialParams {
	glm::uvec4 recipeAndSize { 0u, 256u, 256u, 1u }; ///< recipe, width, height, seed.
	glm::fvec4 colour0 { 1.0f };
	glm::fvec4 colour1 { 1.0f };
	glm::fvec4 colour2 { 1.0f };
	glm::fvec4 colour3 { 0.0f };
	glm::fvec4 params0 { 0.0f };
	glm::fvec4 params1 { 0.0f };
	glm::fvec4 params2 { 0.0f };
	glm::fvec4 params3 { 0.0f }; ///< x: signed distance for edge-gated recipes.
};
static_assert(sizeof(ProceduralMaterialParams) == 144,
		"ProceduralMaterialParams must match the shader's 144-byte block");

/** @brief One GPU-friendly sample: two `float4`s, matching the shader's two output writes. */
struct ProceduralSample {
	glm::fvec4 albedoMicro { 1.0f, 1.0f, 1.0f, 0.0f }; ///< rgb albedo, a micro height.
	glm::fvec4 surface { 0.0f, 0.0f, 20.0f, 0.0f }; ///< metal, shine, gloss, reserved.
};
static_assert(sizeof(ProceduralSample) == 32,
		"ProceduralSample must stay two float4s");

/** @brief Packs each library family into the shared compute block. */
[[nodiscard]] MH_LOTTE_API ProceduralMaterialParams proceduralParams(const WoodStyle& style);
[[nodiscard]] MH_LOTTE_API ProceduralMaterialParams proceduralParams(const MarbleStyle& style);
[[nodiscard]] MH_LOTTE_API ProceduralMaterialParams proceduralParams(const GraniteStyle& style);
[[nodiscard]] MH_LOTTE_API ProceduralMaterialParams proceduralParams(const MetalStyle& style);
[[nodiscard]] MH_LOTTE_API ProceduralMaterialParams proceduralParams(const BrickStyle& style);
[[nodiscard]] MH_LOTTE_API ProceduralMaterialParams proceduralParamsForSand(std::uint32_t seed,
		float rippleScale = 1.0f);
[[nodiscard]] MH_LOTTE_API ProceduralMaterialParams proceduralParamsForSnow(std::uint32_t seed);
[[nodiscard]] MH_LOTTE_API ProceduralMaterialParams proceduralParamsForDirt(std::uint32_t seed);
[[nodiscard]] MH_LOTTE_API ProceduralMaterialParams proceduralParamsForWater(std::uint32_t seed,
		float rippleScale = 1.0f);
[[nodiscard]] MH_LOTTE_API ProceduralMaterialParams proceduralParamsForCloud(std::uint32_t seed,
		float density = 0.5f);
[[nodiscard]] MH_LOTTE_API ProceduralMaterialParams proceduralParamsForGalaxy(std::uint32_t seed,
		float bandAngle = 0.6f);

/** @brief Sets the output grid extents on an already packed block. */
[[nodiscard]] MH_LOTTE_API ProceduralMaterialParams withExtent(ProceduralMaterialParams params,
		std::uint32_t width, std::uint32_t height) noexcept;

/** @brief Reconstructs the CPU `SurfaceMaterial` represented by a packed block. */
[[nodiscard]] MH_LOTTE_API SurfaceMaterial makeProceduralMaterial(
		const ProceduralMaterialParams& params);

/**
 * @brief Evaluates the CPU reference for one packed block at a pixel position.
 *
 * The shader reads `params.params3.x` as the signed distance for edge-gated recipes; the CPU
 * helper takes it explicitly so a test can probe several distances without repacking.
 */
[[nodiscard]] MH_LOTTE_API MaterialSample evaluateProceduralMaterial(
		const ProceduralMaterialParams& params, glm::fvec2 position,
		float signedDistance = 0.0f);

/** @brief Packs a CPU sample into the two-`float4` compute contract. */
[[nodiscard]] MH_LOTTE_API ProceduralSample packProceduralSample(
		const MaterialSample& sample) noexcept;
/** @brief Unpacks a two-`float4` compute sample back into the CPU record. */
[[nodiscard]] MH_LOTTE_API MaterialSample unpackProceduralSample(
		const ProceduralSample& sample) noexcept;

/** @brief Generates the CPU reference image for the block's width and height. */
[[nodiscard]] MH_LOTTE_API std::vector<ProceduralSample> generateProceduralSamples(
		const ProceduralMaterialParams& params);

/**
 * @brief Bakes an arbitrary CPU `SurfaceMaterial` callback into the compute sample contract.
 *
 * This is the pre-bake path for custom callbacks that do not have a packed recipe block:
 * evaluate the callback at each pixel centre `(x + 0.5, y + 0.5)` and upload the resulting
 * `ProceduralSample` rows to a storage buffer for `ProceduralMaterialTextures::recordPack`.
 */
[[nodiscard]] MH_LOTTE_API std::vector<ProceduralSample> bakeSurfaceMaterial(
		const SurfaceMaterial& material, std::uint32_t width, std::uint32_t height,
		float signedDistance = 0.0f);

/** @brief One terrain layer: a packed material and its upper elevation edge. */
struct TerrainGpuLayer {
	ProceduralMaterialParams material;
	float maximumElevation = 0.0f;
};

/** @brief Terrain composition request with up to @ref MaxTerrainLayers layers. */
struct TerrainGpuParams {
	static constexpr std::uint32_t MaxTerrainLayers = 8u;
	std::vector<TerrainGpuLayer> layers;
	float blendWidth = 0.1f;
	float signedDistance = 0.0f;
};

/** @brief CPU reference for one terrain pixel; matches the compute blend rule. */
[[nodiscard]] MH_LOTTE_API ProceduralSample evaluateTerrainPixel(const TerrainGpuParams& params,
		float height, glm::fvec2 position);

/** @brief Generates a terrain sample image from a caller-owned elevation field. */
[[nodiscard]] MH_LOTTE_API std::vector<ProceduralSample> generateTerrainSamples(
		const TerrainGpuParams& params, std::span<const float> elevation,
		std::uint32_t width, std::uint32_t height);

/** @brief Records the GPU terrain layer composition into a sample buffer. */
class MH_LOTTE_API TerrainMaterialPass {
public:
	TerrainMaterialPass();
	~TerrainMaterialPass();
	TerrainMaterialPass(const TerrainMaterialPass&) = delete;
	TerrainMaterialPass& operator=(const TerrainMaterialPass&) = delete;
	TerrainMaterialPass(TerrainMaterialPass&&) noexcept;
	TerrainMaterialPass& operator=(TerrainMaterialPass&&) noexcept;

	[[nodiscard]] static TerrainMaterialPass create(Lotte::Gfx::ResourceFactory& factory,
			std::uint32_t width, std::uint32_t height,
			std::uint32_t maxLayers = TerrainGpuParams::MaxTerrainLayers);
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0; }
	[[nodiscard]] std::uint32_t outputBytes() const noexcept { return outputBytes_; }
	[[nodiscard]] Kld::HandleId outputBuffer() const noexcept { return output_.id(); }

	/** @brief Uploads elevation/layers/edges and records one composition dispatch. */
	void record(CommandBuffer& commands, const TerrainGpuParams& params,
			std::span<const float> elevation);

private:
	struct TerrainSettings {
		glm::uvec4 parameters { 0u };
		glm::fvec4 blend { 0.0f };
	};
	static_assert(sizeof(TerrainSettings) == 32,
			"the terrain settings block must stay 32 bytes");

	Lotte::Gfx::ResourceFactory* factory_ = nullptr;
	std::uint32_t width_ = 0;
	std::uint32_t height_ = 0;
	std::uint32_t maxLayers_ = 0;
	std::uint32_t outputBytes_ = 0;
	Lotte::ComputePipeline pipeline_;
	Buffer output_;
	Buffer elevation_;
	Buffer layerBlocks_;
	Buffer layerEdges_;
	Buffer settings_;
	std::vector<ProceduralMaterialParams> layerData_;
	std::vector<float> edgeData_;
	std::vector<float> elevationData_;
	TerrainSettings settingsData_ {};
};

/** @brief Name of a recipe id; `"unknown"` outside the enum. */
[[nodiscard]] MH_LOTTE_API std::string_view proceduralRecipeName(ProceduralRecipe recipe) noexcept;

/** @brief Records the compute dispatch that evaluates a material into a sample buffer. */
class MH_LOTTE_API ProceduralMaterialPass {
public:
	ProceduralMaterialPass();
	~ProceduralMaterialPass();
	ProceduralMaterialPass(const ProceduralMaterialPass&) = delete;
	ProceduralMaterialPass& operator=(const ProceduralMaterialPass&) = delete;
	ProceduralMaterialPass(ProceduralMaterialPass&&) noexcept;
	ProceduralMaterialPass& operator=(ProceduralMaterialPass&&) noexcept;

	[[nodiscard]] static ProceduralMaterialPass create(Lotte::Gfx::ResourceFactory& factory,
			std::uint32_t width, std::uint32_t height);
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0; }
	[[nodiscard]] std::uint32_t width() const noexcept { return width_; }
	[[nodiscard]] std::uint32_t height() const noexcept { return height_; }
	[[nodiscard]] Kld::HandleId outputBuffer() const noexcept { return output_.id(); }
	[[nodiscard]] std::uint32_t outputBytes() const noexcept { return outputBytes_; }

	/** @brief Uploads @p params (replacing its extents with the pass's) and dispatches. */
	void record(CommandBuffer& commands, ProceduralMaterialParams params);

private:
	Lotte::Gfx::ResourceFactory* factory_ = nullptr;
	std::uint32_t width_ = 0;
	std::uint32_t height_ = 0;
	std::uint32_t outputBytes_ = 0;
	Lotte::ComputePipeline pipeline_;
	Buffer output_;
	Buffer settings_;
	ProceduralMaterialParams settingsData_ {};
};

} // namespace Procedural
} // namespace Lotte

#endif // LTEMATERIALGPU_HPP
