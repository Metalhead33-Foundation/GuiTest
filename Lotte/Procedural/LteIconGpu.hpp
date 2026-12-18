#ifndef LTEICONGPU_HPP
#define LTEICONGPU_HPP
/**
 * @file LteIconGpu.hpp
 * @brief Compute port of the SDF rasteriser and the icon face painter, with CPU references.
 *
 * The raster pass mirrors `rasteriseField`/`IconSdfView::sample`; the paint pass mirrors the
 * bounded core of `paintField` (outline, fill modes, bevel, rim, specular, gloss and the three
 * blend modes). The CPU functions in this header are the references the compute modules
 * transcribe, and `IconComputePass` records both dispatches into storage buffers.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/Procedural/LteIconRenderer.hpp>
#include <Lotte/Procedural/LteIconSdf.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <vector>

namespace Lotte {
namespace Procedural {

/** @brief Rasteriser parameters, matching `IconRasterParams` (80 bytes). */
struct IconGpuRasterParams {
	glm::fvec4 row0 { 1.0f, 0.0f, 0.0f, 0.0f };
	glm::fvec4 row1 { 0.0f, 1.0f, 0.0f, 0.0f };
	glm::fvec4 parameters { 0.0f, 0.0f, 1.0f, 0.0f }; // texelW, texelH, scale, grow
	glm::fvec4 extra { 0.25f, 0.0f, 0.0f, 1.0f }; // msdfTrust, outW, outH, distanceRange
	glm::uvec4 flags { 0u, 0u, 0u, 0u }; // invert, format, payloadW, payloadH
	glm::uvec4 payloadOffset { 0u, 0u, 0u, 0u }; // texel offset into the shared payload
};
static_assert(sizeof(IconGpuRasterParams) == 96,
		"IconGpuRasterParams must match the 96-byte HLSL block");

/** @brief Painter parameters, matching `IconPaintParams` (224 bytes). */
struct IconGpuPaintParams {
	glm::fvec4 hi { 1.0f };
	glm::fvec4 lo { 0.7f };
	glm::fvec4 edge { 0.1f, 0.1f, 0.1f, 0.0f };
	glm::fvec4 rim { 1.0f };
	glm::fvec4 shadow { 0.16f, 0.18f, 0.22f, 3.0f };
	glm::fvec4 light { -0.55f, -0.835f, 0.75f, 0.5f };
	glm::fvec4 halfVector { 0.0f, 0.0f, 1.0f, 0.4f };
	glm::fvec4 materialTint { 1.0f };
	glm::fvec4 innerGlow { 1.0f };
	glm::fvec4 params0 { 1.0f, 20.0f, 0.0f, 0.0f }; // opacity, glossExp, metal, vertGrad
	glm::fvec4 params1 { 0.0f, 0.0f, 0.0f, 1.0f }; // maxDepth, centreX, centreY, radius
	glm::fvec4 params2 { 0.0f, 1.0f, 0.0f, 0.0f }; // rampTop, rampHeight, innerGlowW, pad
	glm::uvec4 region { 0u, 0u, 0u, 0u };
	glm::uvec4 canvas { 0u, 0u, 0u, 0u };
};
static_assert(sizeof(IconGpuPaintParams) == 224,
		"IconGpuPaintParams must match the 224-byte HLSL block");

/** @brief Builds raster parameters from a layer placement and output extents. */
[[nodiscard]] MH_LOTTE_API IconGpuRasterParams makeIconRasterParams(const IconLayerSpec& layer,
		const glm::fmat3& uvToPixels, float grow, std::uint32_t outputWidth,
		std::uint32_t outputHeight);

/** @brief Packs an SDF payload as `float4` texels for the storage-buffer rasteriser. */
[[nodiscard]] MH_LOTTE_API std::vector<glm::fvec4> packIconSdfPayload(const IconSdfView& view);

/** @brief CPU twin of `icon_sdf_raster.comp.hlsl`; returns (sharp, smooth) per pixel. */
[[nodiscard]] MH_LOTTE_API std::vector<glm::fvec2> rasteriseIconField(const IconSdfView& view,
		const IconGpuRasterParams& params);

/** @brief Builds paint parameters from a style and its conservative region. */
[[nodiscard]] MH_LOTTE_API IconGpuPaintParams makeIconPaintParams(const IconLayerStyle& style,
		glm::uvec4 region, float maxDepth, const glm::vec4& lightDirection, float ambient,
		glm::uvec2 canvasSize);

/** @brief CPU twin of the bounded `icon_paint.comp.hlsl` painter for one pixel. */
[[nodiscard]] MH_LOTTE_API glm::fvec4 paintIconPixel(const std::vector<glm::fvec2>& field,
		std::uint32_t width, std::uint32_t height, const IconGpuPaintParams& params,
		std::uint32_t x, std::uint32_t y);

/** @brief Records the SDF raster and icon paint compute dispatches. */
class MH_LOTTE_API IconComputePass {
public:
	IconComputePass();
	~IconComputePass();
	IconComputePass(const IconComputePass&) = delete;
	IconComputePass& operator=(const IconComputePass&) = delete;
	IconComputePass(IconComputePass&&) noexcept;
	IconComputePass& operator=(IconComputePass&&) noexcept;

	[[nodiscard]] static IconComputePass create(Lotte::Gfx::ResourceFactory& factory,
			std::uint32_t width, std::uint32_t height,
			std::uint32_t maxPayloadTexels = 4096u);
	[[nodiscard]] bool isValid() const noexcept { return rasterPipeline_.id() != 0; }
	[[nodiscard]] Kld::HandleId fieldBuffer() const noexcept { return field_.id(); }
	[[nodiscard]] Kld::HandleId paintBuffer() const noexcept { return paint_.id(); }
	[[nodiscard]] std::uint32_t fieldBytes() const noexcept { return fieldBytes_; }
	[[nodiscard]] std::uint32_t paintBytes() const noexcept { return paintBytes_; }

	void recordRasterise(CommandBuffer& commands, const IconSdfView& view,
			const IconGpuRasterParams& params);
	void recordPaint(CommandBuffer& commands, const IconGpuPaintParams& params);

private:
	Lotte::Gfx::ResourceFactory* factory_ = nullptr;
	std::uint32_t width_ = 0;
	std::uint32_t height_ = 0;
	std::uint32_t maxPayloadTexels_ = 0;
	std::uint32_t fieldBytes_ = 0;
	std::uint32_t paintBytes_ = 0;
	Lotte::ComputePipeline rasterPipeline_;
	Lotte::ComputePipeline paintPipeline_;
	Buffer payload_;
	Buffer rasterSettings_;
	Buffer paintSettings_;
	Buffer field_;
	Buffer paint_;
	std::vector<glm::fvec4> payloadData_;
	std::shared_ptr<IconGpuRasterParams> rasterData_;
	std::shared_ptr<IconGpuPaintParams> paintData_;
};

} // namespace Procedural
} // namespace Lotte

#endif // LTEICONGPU_HPP
