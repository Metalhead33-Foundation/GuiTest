#ifndef LTESKINPALETTE_HPP
#define LTESKINPALETTE_HPP
/**
 * @file LteSkinPalette.hpp
 * @brief The joint palette: one `mat4` per joint, and the two device forms it uploads to.
 *
 * Hard skinning needs one matrix per joint per frame - `jointWorld * inverseBind` - and the
 * vertex shader reads it by joint index. This header owns the CPU array, the per-joint
 * composition and the SSBO upload; the alternative device form is the same bytes in a
 * texture.
 *
 * @section lte_skin_palette_forms The two forms
 *
 * | Form | Layout | Why |
 * |---|---|---|
 * | **SSBO** (primary) | `jointCount` x `mat4`, 64 B per joint, indexed by joint id | The natural shape; `recordCreate` / `recordUpdate` record it |
 * | **`RGBA32F` texture** (fallback) | 4 x `jointCount`, one matrix = **four texels**: column `c` of joint `j` at texel `(c, j)` | Devices without storage buffers; the vertex shader does four `texelFetch`es and assembles the `mat4` - no packing, no reconstruction |
 *
 * A matrix is 512 bits in that texture (four 128-bit texels), and `texels()` produces exactly
 * that image, so the fallback is one texture creation away rather than a second data model.
 * The texture *object* is deferred with the skinned draw (see
 * [`docs/graphics/MATERIALS.md`](../../../docs/graphics/MATERIALS.md) §7).
 *
 * @section lte_skin_palette_dq Dual quaternions
 *
 * Matrices first, dual quaternions as the opt-in ~5% path (§7): a DQ payload is 8 floats
 * instead of 16 and sits in the same buffer, or - in the texture form above - in **two**
 * `RGBA32F` texels (real part, dual part) instead of four. `SkinPalette` therefore does not
 * change shape for it; only the per-joint conversion and the shader's gather do.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace Lotte {
namespace Gfx {

/**
 * @brief The CPU-side joint palette: one skinning matrix per joint.
 *
 * A plain array of matrices, mutable per frame, with the one composition the engine uses:
 * `skinningMatrix = jointWorld * inverseBindMatrix`.
 */
class MH_LOTTE_API SkinPalette
{
  public:
	/**
	 * @brief Constructs a palette of @p jointCount identity matrices.
	 * @param jointCount Number of joints.
	 */
	explicit SkinPalette(std::uint32_t jointCount = 0);

	/**
	 * @brief Resizes the palette, keeping the matrices that still fit.
	 * @param jointCount New number of joints; new entries are identities.
	 */
	void resize(std::uint32_t jointCount);

	/**
	 * @brief Number of joints.
	 * @return The count.
	 */
	[[nodiscard]] std::uint32_t jointCount() const noexcept
	{
		return static_cast<std::uint32_t>(matrices_.size());
	}

	/**
	 * @brief Writes one joint's skinning matrix.
	 * @param joint Joint index; ignored when out of range.
	 * @param skinningMatrix Ready-made skinning matrix.
	 */
	void setJoint(std::uint32_t joint, const glm::mat4& skinningMatrix);

	/**
	 * @brief Composes and writes one joint's skinning matrix.
	 * @param joint Joint index; ignored when out of range.
	 * @param jointWorld The joint's world transform this frame.
	 * @param inverseBindMatrix The joint's inverse bind pose from the asset.
	 */
	void setJoint(std::uint32_t joint, const glm::mat4& jointWorld,
				  const glm::mat4& inverseBindMatrix);

	/**
	 * @brief The matrices, in joint order.
	 * @return The matrices.
	 */
	[[nodiscard]] std::span<const glm::mat4> matrices() const noexcept { return matrices_; }

	/**
	 * @brief The same data as bytes, for a buffer upload.
	 * @return The byte view.
	 */
	[[nodiscard]] std::span<const std::byte> bytes() const noexcept;

	/**
	 * @brief The palette as an `RGBA32F` image: width 4, height `jointCount`.
	 * @return `jointCount * 16` floats, column `c` of joint `j` at texel `(c, j)`.
	 */
	[[nodiscard]] std::vector<float> texels() const;

	/**
	 * @brief Width of the texel form.
	 * @return `4` - one texel per matrix column.
	 */
	static constexpr std::uint32_t texelWidth = 4;

  private:
	/// @brief One skinning matrix per joint.
	std::vector<glm::mat4> matrices_;
};

/**
 * @brief A palette uploaded into a storage buffer.
 *
 * Owns the CPU palette (so the recorded payloads stay valid until submit) and the Kaldi buffer
 * proxy. @ref recordCreate is a one-time call; @ref recordUpdate is the per-frame one.
 */
class MH_LOTTE_API UploadedSkinPalette
{
  public:
	/**
	 * @brief Constructs a palette for @p jointCount joints.
	 * @param jointCount Number of joints.
	 */
	explicit UploadedSkinPalette(std::uint32_t jointCount = 0);

	/** @brief Move-constructs. */
	UploadedSkinPalette(UploadedSkinPalette&&) noexcept = default;
	/** @brief Move-assigns. */
	UploadedSkinPalette& operator=(UploadedSkinPalette&&) noexcept = default;
	/** @brief Not copyable: the buffer is owned. */
	UploadedSkinPalette(const UploadedSkinPalette&) = delete;
	/** @brief Not copyable: the buffer is owned. */
	UploadedSkinPalette& operator=(const UploadedSkinPalette&) = delete;

	/**
	 * @brief The palette to fill this frame.
	 * @return The mutable palette.
	 */
	[[nodiscard]] SkinPalette& palette() noexcept { return cpu; }

	/**
	 * @brief The palette as it was last written.
	 * @return The palette.
	 */
	[[nodiscard]] const SkinPalette& palette() const noexcept { return cpu; }

	/**
	 * @brief Records the storage buffer creation, once.
	 * @param commands Dispatcher that receives the command.
	 */
	void recordCreate(CommandBuffer& commands);

	/**
	 * @brief Records a full upload of the current matrices.
	 * @param commands Dispatcher that receives the command.
	 *
	 * Does nothing before @ref recordCreate has run.
	 */
	void recordUpdate(CommandBuffer& commands);

	/**
	 * @brief Whether the storage buffer exists.
	 * @return True after @ref recordCreate.
	 */
	[[nodiscard]] bool isValid() const noexcept { return buffer.has_value(); }

	/**
	 * @brief The palette storage buffer handle, or zero before @ref recordCreate.
	 * @return The Kaldi handle the skinned draw binds.
	 */
	[[nodiscard]] Kld::HandleId bufferHandle() const noexcept
	{
		return buffer.has_value() ? buffer->id() : 0;
	}

	/**
	 * @brief Byte size of the palette, which is also the buffer size.
	 * @return `jointCount * sizeof(glm::mat4)`.
	 */
	[[nodiscard]] std::uint32_t sizeBytes() const noexcept
	{
		return static_cast<std::uint32_t>(cpu.bytes().size());
	}

  private:
	/// @brief The CPU palette the recorded payloads point at.
	SkinPalette cpu;
	/// @brief The storage buffer, once created.
	std::optional<Buffer> buffer;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTESKINPALETTE_HPP

