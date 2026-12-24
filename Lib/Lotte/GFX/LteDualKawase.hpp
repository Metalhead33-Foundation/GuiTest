#ifndef LTEDUALKAWASE_HPP
#define LTEDUALKAWASE_HPP
/**
 * @file LteDualKawase.hpp
 * @brief Dual-Kawase blur: the CPU reference and the compute pass over storage-image targets.
 *
 * `docs/graphics/BLUR.md` §5 and §7 describe the downsampled bilinear-tap blur and its
 * energy-preserving up step. This file is the standalone construction: a down kernel that
 * samples a centre texel at weight 4 and the four diagonal half-texel taps at weight 1, divided
 * by 8, followed by an up kernel that samples the four axis taps at weight 1 and the four
 * diagonal taps at weight 2, divided by 12. Every tap is a bilinear fetch, so the pair is also
 * a two-tap average per axis - the Kawase argument - measured on a coarse grid.
 *
 * The GPU half is a compute pass, not a fullscreen fragment pass: it writes a storage image,
 * needs no rasterizer state and can be dispatched directly at each level's extent. The targets
 * are `Gfx::StorageTarget` (`GFX/LteRenderTarget.hpp`), and each dispatch is followed by
 * `recordImageBarrier` so a Vulkan read is ordered behind the compute write. The fragment path
 * of `Gfx::BlurPass` remains the model for the separable construction; the two share only the
 * CPU-reference pattern.
 *
 * The kernel weights follow the dual-Kawase formulation published in Marius Bjørge's
 * *Bandwidth-Efficient Rendering* notes and implemented by the AcerolaFX-Godot project
 * (MIT, Copyright (c) 2026 Acerola, <https://github.com/GarrettGunnell/AcerolaFX-Godot>);
 * `docs/graphics/BLUR.md` carries both references.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief Shape of the dual-Kawase chain. */
struct DualKawaseSettings {
	/// @brief Number of halving levels, clamped to 1..@ref MaximumLevels; 4 reaches 1/16.
	std::uint32_t levels = 4;
	/// @brief Multiplier on the texel offset; values `<= 0` resolve to the minimum 1e-3.
	float sampleDistance = 1.0f;

	/// @brief Largest chain the pass allocates targets for.
	static constexpr std::uint32_t MaximumLevels = 6;
};

/**
 * @brief The level count a setting resolves to.
 * @param settings Requested chain shape.
 * @return At least 1 and at most @ref DualKawaseSettings::MaximumLevels.
 */
[[nodiscard]] MH_LOTTE_API std::uint32_t dualKawaseLevelCount(
		const DualKawaseSettings& settings) noexcept;

/**
 * @brief The sample distance a setting resolves to.
 * @param settings Requested chain shape.
 * @return A positive multiplier (`>= 1e-3`).
 */
[[nodiscard]] MH_LOTTE_API float dualKawaseSampleDistance(
		const DualKawaseSettings& settings) noexcept;

/**
 * @brief Extent of @p level of a chain over an image of extent @p extent.
 * @param extent Source extent in pixels; zero returns zero.
 * @param level Level index; `0` is the source extent and each step halves with `ceil`.
 * @return `max(1, ceil(extent / 2^level))` for a non-zero extent.
 */
[[nodiscard]] MH_LOTTE_API std::uint16_t dualKawaseLevelExtent(std::uint16_t extent,
		std::uint32_t level) noexcept;

/**
 * @brief CPU reference of the down kernel: one half-extent level of the chain.
 * @param source Row-major linear texels, `width * height` entries.
 * @param width Source width in texels; @param height Source height in texels.
 * @param sampleDistance Multiplier on the target texel offset; clamped to `>= 1e-3`.
 * @return The `ceil(width/2) x ceil(height/2)` result; empty for unusable input.
 *
 * For each destination texel the centre tap has weight 4 and the four diagonal taps at
 * `(±0.5, ±0.5)` destination texels have weight 1, divided by 8. Sampling uses
 * `Elv::Util::bilinearSample` with clamped edges, the same arithmetic the shader's linear
 * sampler performs.
 */
[[nodiscard]] MH_LOTTE_API std::vector<glm::fvec3> dualKawaseDown(
		std::span<const glm::fvec3> source, std::uint32_t width, std::uint32_t height,
		float sampleDistance = 1.0f);

/**
 * @brief CPU reference of the up kernel: one double-extent level of the chain.
 * @param source Row-major linear texels of the coarser level, `width * height` entries.
 * @param width Coarser width; @param height Coarser height.
 * @param targetWidth Wider target extent; @param targetHeight Wider target extent.
 * @param sampleDistance Multiplier on the target texel offset; clamped to `>= 1e-3`.
 * @return The `targetWidth x targetHeight` result; empty for unusable input.
 *
 * Axis taps at one destination texel have weight 1 and diagonal taps at half a destination texel
 * have weight 2, divided by 12. The offsets are in the *target's* texel units, matching the
 * shader's `texelSize = 1 / targetExtent`.
 */
[[nodiscard]] MH_LOTTE_API std::vector<glm::fvec3> dualKawaseUp(
		std::span<const glm::fvec3> source, std::uint32_t width, std::uint32_t height,
		std::uint32_t targetWidth, std::uint32_t targetHeight, float sampleDistance = 1.0f);

/**
 * @brief CPU reference of the whole chain: down `levels` steps, then up `levels` steps.
 * @param source Row-major linear texels, `width * height` entries.
 * @param width Source width; @param height Source height.
 * @param settings Chain shape.
 * @return A full-extent image; empty for unusable input.
 */
[[nodiscard]] MH_LOTTE_API std::vector<glm::fvec3> dualKawaseBlur(
		std::span<const glm::fvec3> source, std::uint32_t width, std::uint32_t height,
		const DualKawaseSettings& settings = {});

/**
 * @brief Records the dual-Kawase chain as compute passes over storage-image targets.
 *
 * Move-only, like `BlurPass`/`BloomPass`. `create` allocates one `StorageTarget` per level
 * (level 0 is the full-extent result, level `i` is `ceil(extent / 2^i)`), one compute pipeline
 * and the per-pass constant buffers; `record` walks the levels down and back up. A pass never
 * reads the image it writes, and a memory barrier follows every dispatch.
 */
class MH_LOTTE_API DualKawasePass {
public:
	/** @brief Creates an empty, invalid pass. */
	DualKawasePass();
	~DualKawasePass();
	DualKawasePass(const DualKawasePass&) = delete;
	DualKawasePass& operator=(const DualKawasePass&) = delete;
	DualKawasePass(DualKawasePass&&) noexcept;
	DualKawasePass& operator=(DualKawasePass&&) noexcept;

	/**
	 * @brief Creates the pipeline, the sampler, the per-level targets and their blocks.
	 * @param factory Factory that records every create/destroy command.
	 * @param width Source width in pixels; must be non-zero.
	 * @param height Source height in pixels; must be non-zero.
	 * @param settings Chain shape.
	 * @return The pass.
	 * @throws std::invalid_argument When an extent is zero.
	 */
	[[nodiscard]] static DualKawasePass create(ResourceFactory& factory, std::uint16_t width,
			std::uint16_t height, const DualKawaseSettings& settings = {});

	/** @brief True when the compute pipeline and the result target exist. */
	[[nodiscard]] bool isValid() const noexcept
	{
		return pipeline_.id() != 0 && !levels_.empty() && levels_.front().isValid();
	}
	/** @brief Number of halving levels the pass allocated (clamped from the settings). */
	[[nodiscard]] std::uint32_t levelCount() const noexcept;
	/** @brief Width of @p level in pixels; level 0 is the full-extent result. */
	[[nodiscard]] std::uint16_t levelWidth(std::uint32_t level) const noexcept;
	/** @brief Height of @p level in pixels; level 0 is the full-extent result. */
	[[nodiscard]] std::uint16_t levelHeight(std::uint32_t level) const noexcept;
	/** @brief The image handle of the full-extent result. */
	[[nodiscard]] Kld::HandleId resultImage() const noexcept;
	/** @brief The storage target holding the full-extent result. */
	[[nodiscard]] const StorageTarget& resultTarget() const noexcept { return levels_.front(); }
	/** @brief The settings the pass was created with. */
	[[nodiscard]] const DualKawaseSettings& settings() const noexcept { return settings_; }

	/**
	 * @brief Records the down chain and the up chain from @p source.
	 * @param source Source image handle (a render target's colour image or a texture).
	 * @throws std::logic_error When the pass is invalid.
	 *
	 * Each pass binds the source at sampled-texture slot 0, the storage target at storage-image
	 * slot 0, the per-pass block at storage-buffer slot 0 and dispatches an 8x8 workgroup grid
	 * over the target's extent. A memory barrier follows every dispatch.
	 */
	void record(Kld::HandleId source);

private:
	/// @brief The heap block the create commands keep pointers into until submission.
	struct Layout;
	/// @brief Per-pass constants, laid out for `dual_kawase.comp`'s `DualKawaseConstants`.
	struct Uniforms {
		glm::fvec4 params { 1.0f, 0.0f, 0.0f, 0.0f }; ///< x sampleDistance, y mode, z/w target size.
		glm::fvec4 texelSize { 1.0f, 1.0f, 0.0f, 0.0f }; ///< x/y one target texel, z/w reserved.
	};
	static_assert(sizeof(Uniforms) == 32,
			"the dual-Kawase block must stay one 32-byte uniform block");

	/// @brief Records one dispatch, its bindings and the barrier that follows it.
	void recordPass(Kld::HandleId input, const StorageTarget& destination,
			const Buffer& constants);

	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline pipeline_;
	Sampler sampler_;
	std::vector<StorageTarget> levels_;
	std::vector<Buffer> downBuffers_;
	std::vector<Buffer> upBuffers_;
	std::vector<std::shared_ptr<Uniforms> > downData_;
	std::vector<std::shared_ptr<Uniforms> > upData_;
	DualKawaseSettings settings_ {};
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEDUALKAWASE_HPP
