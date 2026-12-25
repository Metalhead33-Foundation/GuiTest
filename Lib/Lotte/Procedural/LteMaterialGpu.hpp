#ifndef LTEMATERIALGPU_HPP
#define LTEMATERIALGPU_HPP
/**
 * @file LteMaterialGpu.hpp
 * @brief The packed procedural-material block the compute shaders read, and the passes that
 *        upload it.
 *
 * The block is fixed: 144 bytes, the recipe id plus four colours, three parameter vectors and
 * the signed distance `procedural_material.comp.hlsl` reads. It carries no recipe: the recipe
 * *ids* (`ProceduralRecipe`) and the two compute passes (`ProceduralMaterialPass`,
 * `TerrainMaterialPass`, which `TerrainMaterialPass`-driven terrain nodes record) are shared
 * engine machinery, and this header is where they live.
 *
 * The recipes themselves - the style packers (`proceduralParams`), the reconstruction of the
 * CPU `SurfaceMaterial` (`makeProceduralMaterial`) and every CPU reference
 * (`evaluateProceduralMaterial`, `generateProceduralSamples`, `evaluateTerrainPixel`, ...) -
 * live in the procedural-material plugin (`Plugins/Procedural/LteProceduralMaterialEval.hpp`).
 * That split is what keeps Lotte free of the recipe library.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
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
