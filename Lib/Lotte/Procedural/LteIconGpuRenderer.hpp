#ifndef LTEICONGPURENDERER_HPP
#define LTEICONGPURENDERER_HPP
/**
 * @file LteIconGpuRenderer.hpp
 * @brief Full compute icon compositor: flat stacks, whole-stack shadows/glow, material fills
 *        and the ray-cast stone cube.
 *
 * `IconComputePass` remains the small raster+face seam used by the bounded tests. This renderer
 * orchestrates the complete CPU icon pipeline's GPU twin:
 *
 * - per-layer rasterisation and per-role field union / `Cut` subtraction;
 * - deep-distance EDT, normals, bounds/max-depth contexts;
 * - built-in `LteGuiMaterials` material fills;
 * - the full per-layer painter (shadow, glow, extrusion, outline, patterns, material, lighting,
 *   blend modes), whole-stack shadow/glow and resolve;
 * - the cube's stone faces, dish field, emblem overlay/bleed, ray-cast shading and halo/shadow.
 *
 * A resolved `RGBA8U` storage image is exposed as the present image for a `RenderSurface`
 * adapter such as Sandbox's icon view.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/Procedural/LteIconRenderer.hpp>
#include <Lotte/Procedural/LteIconSdf.hpp>
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace Lotte {
namespace Procedural {

/** @brief Records the full GPU icon pipeline for one icon and keeps its presentable image. */
class MH_LOTTE_API IconGpuRenderer {
public:
	IconGpuRenderer();
	~IconGpuRenderer();
	IconGpuRenderer(const IconGpuRenderer&) = delete;
	IconGpuRenderer& operator=(const IconGpuRenderer&) = delete;
	IconGpuRenderer(IconGpuRenderer&&) noexcept;
	IconGpuRenderer& operator=(IconGpuRenderer&&) noexcept;

	/**
	 * @brief Creates the compute pipelines, buffers and the presentable output image.
	 * @param factory Resource factory that records every create/destroy command.
	 * @param outputSize Icon canvas size in pixels.
	 * @param faceResolution Cube working face size; clamped to at least 32.
	 * @param maxLayers Maximum layer count in one icon.
	 * @param maxPayloadTexels Maximum payload texels across all layers of an icon.
	 */
	[[nodiscard]] static IconGpuRenderer create(Lotte::Gfx::ResourceFactory& factory,
			std::uint32_t outputSize, std::uint32_t faceResolution = 128u,
			std::uint32_t maxLayers = 16u, std::uint32_t maxPayloadTexels = 65536u);
	[[nodiscard]] bool isValid() const noexcept;
	[[nodiscard]] std::uint32_t size() const noexcept { return outputSize_; }
	[[nodiscard]] Kld::HandleId presentImage() const noexcept;

	/**
	 * @brief Records the compute dispatches for @p spec and resolves into @ref presentImage.
	 *
	 * The CPU renderer remains the reference. A `Material` fill whose style has no built-in
	 * `materialRecipe` metadata falls back to the style's `hi` colour.
	 */
	void record(CommandBuffer& commands, const IconSpec& spec, const IconRenderSettings& settings);

private:
	struct Pipelines;
	struct Buffers;

	Lotte::Gfx::ResourceFactory* factory_ = nullptr;
	std::uint32_t outputSize_ = 0;
	std::uint32_t faceResolution_ = 128;
	std::uint32_t capacity_ = 0;
	std::uint32_t maxLayers_ = 0;
	std::uint32_t maxPayloadTexels_ = 0;
	Lotte::ComputePipeline rasterPipeline_;
	std::unique_ptr<Pipelines> pipelines_;
	std::unique_ptr<Buffers> buffers_;
};

} // namespace Procedural
} // namespace Lotte

#endif // LTEICONG
