#ifndef LTEOUTLINEPASS_HPP
#define LTEOUTLINEPASS_HPP
/**
 * @file LteOutlinePass.hpp
 * @brief Selection outline: a depth-tested mask of the picked geometry and an edge-detect
 *        composite over the scene colour.
 *
 * The picking seam (`Elv::Util::Ray`, `GltfSceneView::pick`) answers *what* was clicked; this pass
 * is the GPU half that draws it. It takes the pick's silhouette as a mask rather than a stencil
 * shell, for two reasons that are already settled in this tree: the scene target's depth is
 * `DEPTH_COMPONENT24` (no stencil aspect), and `RenderTargetDescription::externalDepth` already
 * lets a pass depth-test against the scene's existing depth (`WboitPass` was its first user).
 *
 * @section lte_outline_pass_flow The two recordings
 *
 * 1. **Mask** - `recordMask` clears the mask target to 0, then draws the selected geometry into
 *    it with `LessOrEqual` depth testing against the shared scene depth (writes off), so only
 *    the selection's visible fragments are marked. The mask pipelines pair the scene vertex
 *    stages (`lambert.vert` for world-space items, `lambert_instanced.vert` for
 *    `EXT_mesh_gpu_instancing`) with `outline.frag`, which writes a constant coverage value; no
 *    new vertex layout or per-instance decode is introduced.
 * 2. **Composite** - `record` runs `outline.comp.hlsl`, which reads the scene colour and the mask
 *    and tints the mask's inner silhouette boundary with `OutlineSettings::colour`. The result is
 *    a separate target so the compute pass never samples and writes the same image; `HdrChain`
 *    chains it into the scene colour before bloom.
 *
 * The inner boundary (a set mask pixel with a clear neighbour within `thickness`, where
 * out-of-bounds counts as clear) is deliberate: an occluder in front of the selection is already
 * clear in the mask, so the outline never paints over it and never bleeds outside the silhouette.
 *
 * @section lte_outline_pass_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the picked item and its per-instance records | `Gfx::OutlineDraw::mesh` (`MeshView`), `InstanceBuffer` (`GFX/LteInstancing.hpp`) | a second draw description or instance buffer |
 * | the mask vertex transform | `lambert.vert` / `lambert_instanced.vert` as the mask vertex stages | a second world-space or instanced vertex shader |
 * | the scene depth for occlusion | `RenderTargetDescription::externalDepth` (the same seam `WboitPass` uses) | a second depth buffer or a depth fetch in the shader |
 * | the mask draw | `Gfx::recordBind` / `Gfx::recordDraw` / `Gfx::recordDrawInstanced` (`GFX/LteMesh.hpp`) | another draw recorder |
 * | the pass bracket, storage resolve and barrier | `RenderTarget`, `recordImageBarrier` (`GFX/LteRenderTarget.hpp`) | a second begin/end or barrier helper |
 * | the `[0, 1]` clamp | `Elv::Util::clamp01` | a private clamp |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/GFX/LteForwardPass.hpp>
#include <Lotte/GFX/LteMesh.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteSkinPalette.hpp>
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace Lotte {
namespace Gfx {

class InstanceBuffer;

/// @brief Maximum inner-outline thickness in pixels (`kOutlineMaxThickness`).
inline constexpr std::uint32_t kOutlineMaxThickness = 4u;

/** @brief The selection outline's colour, opacity and thickness. */
struct OutlineSettings {
	/// @brief Linear colour blended into the scene on the silhouette boundary.
	glm::fvec3 colour { 1.0f, 0.62f, 0.16f };
	/// @brief Blend amount, clamped to `[0, 1]`.
	float opacity = 1.0f;
	/// @brief Inner-outline thickness in pixels, clamped to `1..kOutlineMaxThickness`.
	std::uint32_t thickness = 2u;
};

/** @brief The clamped thickness both the CPU reference and the compute shader use. */
[[nodiscard]] inline std::uint32_t outlineThickness(const OutlineSettings& settings) noexcept
{
	return std::clamp(settings.thickness, 1u, kOutlineMaxThickness);
}

/**
 * @brief True when a set mask pixel lies on the selected silhouette's inner boundary.
 * @param mask One byte per pixel, row-major from the top-left; a value above 127 counts as set.
 * @param width Mask width in pixels.
 * @param height Mask height in pixels.
 * @param x Pixel column under test.
 * @param y Pixel row under test.
 * @param thickness Inner-outline thickness in pixels; clamped to `1..kOutlineMaxThickness`.
 * @return True when `(x, y)` is set and any pixel in the `(2*thickness+1)^2` neighbourhood
 *         (excluding the centre, out-of-bounds counted as clear) is clear.
 *
 * The mask marks only the visible fragments of the selected geometry (its pass depth-tests
 * against the scene depth), so its boundary is the visible silhouette: an occluder in front of
 * the selection is clear in the mask and is never painted over. `outline.comp.hlsl` scans the
 * same square neighbourhood and applies the same out-of-bounds rule.
 */
[[nodiscard]] inline bool outlineMaskEdge(std::span<const std::uint8_t> mask,
										  std::uint32_t width, std::uint32_t height,
										  std::uint32_t x, std::uint32_t y,
										  std::uint32_t thickness = 1u) noexcept
{
	if (width == 0 || height == 0 || x >= width || y >= height
		|| mask.size() < static_cast<std::size_t>(width) * height) {
		return false;
	}
	const auto setAt = [&](std::int32_t px, std::int32_t py) noexcept {
		if (px < 0 || py < 0 || px >= static_cast<std::int32_t>(width)
			|| py >= static_cast<std::int32_t>(height)) {
			return false;
		}
		return mask[static_cast<std::size_t>(py) * width + static_cast<std::size_t>(px)] > 127u;
	};
	if (!setAt(static_cast<std::int32_t>(x), static_cast<std::int32_t>(y))) {
		return false;
	}
	const std::int32_t radius =
		static_cast<std::int32_t>(std::clamp(thickness, 1u, kOutlineMaxThickness));
	for (std::int32_t dy = -radius; dy <= radius; ++dy) {
		for (std::int32_t dx = -radius; dx <= radius; ++dx) {
			if (dx == 0 && dy == 0) {
				continue;
			}
			if (!setAt(static_cast<std::int32_t>(x) + dx, static_cast<std::int32_t>(y) + dy)) {
				return true;
			}
		}
	}
	return false;
}

/**
 * @brief Composites one outline pixel over @p sceneColour.
 * @param sceneColour Linear scene colour at the pixel.
 * @param edge Whether the pixel is on the mask's inner silhouette boundary.
 * @param settings Outline colour and opacity.
 * @return The scene colour unchanged when not an edge; otherwise mixed toward the outline colour.
 */
[[nodiscard]] inline glm::vec3 compositeOutline(const glm::vec3& sceneColour, bool edge,
												const OutlineSettings& settings) noexcept
{
	if (!edge) {
		return sceneColour;
	}
	return glm::mix(sceneColour, settings.colour, Elv::Util::clamp01(settings.opacity));
}

/**
 * @brief The full CPU reference for one pixel: edge test plus composite.
 * @param sceneColour Linear scene colour at `(x, y)`.
 * @param mask One byte per pixel, row-major from the top-left; a value above 127 counts as set.
 * @param width Mask width in pixels.
 * @param height Mask height in pixels.
 * @param x Pixel column.
 * @param y Pixel row.
 * @param settings Outline colour, opacity and thickness.
 * @return The colour `outline.comp.hlsl` writes for the same pixel and mask.
 */
[[nodiscard]] inline glm::vec3 outlinePixel(const glm::vec3& sceneColour,
											std::span<const std::uint8_t> mask,
											std::uint32_t width, std::uint32_t height,
											std::uint32_t x, std::uint32_t y,
											const OutlineSettings& settings = {}) noexcept
{
	return compositeOutline(sceneColour,
		outlineMaskEdge(mask, width, height, x, y, outlineThickness(settings)), settings);
}

/** @brief One selected draw submitted to the outline mask stage. */
struct OutlineDraw {
	/// @brief Uploaded mesh to bind. Its layout is the mask pipeline's vertex layout.
	MeshView mesh;
	/// @brief Submesh range to draw; `range.instanceCount` is the instance count when
	///        @ref instances is set.
	MeshDrawRange range;
	/// @brief Per-instance records for an instanced item, or `nullptr` for a world-space draw.
	const InstanceBuffer* instances = nullptr;
	/// @brief Uploaded storage-buffer skin palette for a skinned item, or `nullptr`.
	UploadedSkinPalette* skinPalette = nullptr;
	/// @brief Uploaded texture skin palette for a texture-bound skinned item, or `nullptr`.
	UploadedSkinPaletteTexture* skinPaletteTexture = nullptr;
};

/** @brief Owns the selection mask target, the mask stage and the outline composite. */
class MH_LOTTE_API OutlinePass {
public:
	OutlinePass();
	~OutlinePass();
	OutlinePass(const OutlinePass&) = delete;
	OutlinePass& operator=(const OutlinePass&) = delete;
	OutlinePass(OutlinePass&&) noexcept;
	OutlinePass& operator=(OutlinePass&&) noexcept;

	/**
	 * @brief Creates the mask target, the result target and the outline compute pipeline.
	 * @param factory Factory that records every create/destroy command.
	 * @param width Target width in pixels; must be non-zero.
	 * @param height Target height in pixels; must be non-zero.
	 * @param conventions Clip-space conventions of the target.
	 * @param sharedDepth Externally owned depth image attached to the mask target, or `0` for a
	 *        depth-less mask (no occlusion). `HdrChain` passes the scene target's depth image.
	 * @throws std::invalid_argument When an extent is zero.
	 *
	 * The mask target is `RGBA8U` and clears to `(0, 0, 0, 0)`; the result target is `RGBA16F`.
	 */
	[[nodiscard]] static OutlinePass create(ResourceFactory& factory, std::uint16_t width,
			std::uint16_t height, ClipSpaceConventions conventions = {},
			Kld::HandleId sharedDepth = 0);

	[[nodiscard]] bool isValid() const noexcept
	{
		return pipeline_.id() != 0 && mask_.isValid() && result_.isValid();
	}

	/**
	 * @brief Installs the mask pipelines.
	 * @param worldPipeline `lambert.vert` + `outline.frag` over the scene vertex layout.
	 * @param instancedPipeline `lambert_instanced.vert` + `outline.frag`, or an empty pipeline when
	 *        instanced items are not selected.
	 * @throws std::invalid_argument When @p worldPipeline has no shader binary.
	 * @throws std::logic_error When the pass is invalid or has no factory.
	 *
	 * The world layout declares `FrameUniforms` at `b0`; the instanced layout adds the
	 * per-instance storage buffer at slot 1 of set 3, the same slot `lambert_instanced.vert`
	 * declares in `ForwardPass::createInstanced`.
	 */
	void setMaskPipelines(const Pipeline& worldPipeline,
			const Pipeline& instancedPipeline = Pipeline());

	/**
	 * @brief Installs the skinned mask pipeline (`lambert_skinned[_dq][_tex].vert` + `outline.frag`).
	 * @param skinnedPipeline Skinned vertex + `outline.frag` pipeline over the canonical 8-channel layout.
	 * @param binding Storage buffer (slot 0 of set 3) or `RGBA32F` palette texture (`SkinPaletteTextureSlot`).
	 * @throws std::invalid_argument When @p skinnedPipeline has no shader binary.
	 * @throws std::logic_error When the pass is invalid or has no factory.
	 */
	void setSkinnedMaskPipeline(const Pipeline& skinnedPipeline,
			SkinPaletteBinding binding = SkinPaletteBinding::StorageBuffer);

	/** @brief True when the world-space mask pipeline is installed. */
	[[nodiscard]] bool hasMaskPipelines() const noexcept
	{
		return worldMaskHandle_.id() != 0;
	}

	/** @brief True when a skinned mask pipeline is installed. */
	[[nodiscard]] bool hasSkinnedMaskPipeline() const noexcept
	{
		return skinnedMaskHandle_.id() != 0;
	}

	/**
	 * @brief Clears the mask target and records @p draws into it.
	 * @param frame Camera and lights for this frame (the mask vertex stage binds `FrameUniforms`
	 *        at `b0`).
	 * @param draws Selected draws; empty still clears the mask (a miss clears the outline).
	 * @throws std::logic_error When the pass is invalid or the mask stage has no pipeline, when a
	 *         draw supplies an instance buffer but no instanced mask pipeline is installed, when
	 *         the instance buffer is invalid, or when a range asks for more instances than were
	 *         uploaded.
	 *
	 * The mask pass loads the shared depth (never clears it), depth-tests `LessOrEqual` with
	 * depth writes off, disables culling, and draws the same mesh/range through the world or
	 * instanced mask pipeline.
	 */
	void recordMask(const FrameUniforms& frame, std::span<const OutlineDraw> draws);

	/**
	 * @brief Composites the mask's inner silhouette boundary over @p background.
	 * @param background Linear scene colour image.
	 * @param settings Outline colour, opacity and thickness.
	 * @throws std::logic_error When the pass is invalid.
	 */
	void record(Kld::HandleId background, const OutlineSettings& settings = {});

	/** @brief The `RGBA8U` selection mask (r is set where the selected geometry is visible). */
	[[nodiscard]] const RenderTarget& maskTarget() const noexcept { return mask_; }
	/** @brief The selection mask image. */
	[[nodiscard]] Kld::HandleId maskImage() const noexcept { return mask_.colorImage().id(); }
	/** @brief The composited result target. */
	[[nodiscard]] const RenderTarget& resultTarget() const noexcept { return result_; }
	/** @brief The composited colour image. */
	[[nodiscard]] Kld::HandleId resultImage() const noexcept { return result_.colorImage().id(); }

private:
	struct Uniforms {
		float flipV = 0.0f;
		float targetTexelX = 0.0f;
		float targetTexelY = 0.0f;
		float thickness = 1.0f;
		glm::fvec4 colour { 1.0f, 0.62f, 0.16f, 1.0f };
	};
	static_assert(sizeof(Uniforms) == 32,
			"the outline block must stay one 32-byte uniform block");

	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline pipeline_;
	Sampler sampler_;
	RenderTarget mask_;
	RenderTarget result_;
	Buffer uniforms_;
	std::shared_ptr<Uniforms> uniformData_;
	ClipSpaceConventions conventions_;
	/// @brief Mask pipelines; the `Pipeline`s own the SPIR-V/attributes the handles point at.
	Pipeline worldMaskPipeline_;
	Pipeline instancedMaskPipeline_;
	Pipeline skinnedMaskPipeline_;
	Lotte::Pipeline worldMaskHandle_;
	Lotte::Pipeline instancedMaskHandle_;
	Lotte::Pipeline skinnedMaskHandle_;
	SkinPaletteBinding skinnedMaskBinding_ = SkinPaletteBinding::StorageBuffer;
	/// @brief Per-frame `FrameUniforms` upload and its payload (retained until submission).
	Buffer frameBuffer_;
	std::shared_ptr<FrameUniforms> frameData_;
	/// @brief Identity `ObjectUniforms` (`b4`) bound for skinned mask draws.
	Buffer objectBuffer_;
	std::shared_ptr<ObjectUniforms> objectData_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEOUTLINEPASS_HPP
