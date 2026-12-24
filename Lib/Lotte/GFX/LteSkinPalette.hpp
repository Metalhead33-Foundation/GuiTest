#ifndef LTESKINPALETTE_HPP
#define LTESKINPALETTE_HPP
/**
 * @file LteSkinPalette.hpp
 * @brief The joint palette: one matrix - or one dual quaternion - per joint, and its device forms.
 *
 * Hard skinning needs one transform per joint per frame - `jointWorld * inverseBind` - and the
 * vertex shader reads it by joint index. This header owns the CPU array, the per-joint
 * composition, the dual-quaternion encoding and both device forms of the payload: a read-only
 * storage buffer and an `RGBA32F` image.
 *
 * @section lte_skin_palette_forms The two forms
 *
 * | Form | Matrix payload | Dual-quaternion payload |
 * |---|---|---|
 * | **SSBO** (primary) | `jointCount` x `mat4`, 64 B a joint | `jointCount` x two `float4`s (real, dual), 32 B a joint |
 * | **`RGBA32F` texture** (fallback) | 4 x `jointCount`: column `c` of joint `j` at texel `(c, j)` | 2 x `jointCount`: real at `(0, j)`, dual at `(1, j)` |
 *
 * A matrix is 512 bits in the texture (four 128-bit texels) and a dual quaternion is 256 bits
 * (two texels), so the fallback is one texture creation away rather than a second data model:
 * `SkinPalette::texels()` produces exactly that image. `UploadedSkinPalette` records the SSBO,
 * `UploadedSkinPaletteTexture` records the texture; both take a `SkinPaletteForm`.
 *
 * @section lte_skin_palette_dq Dual quaternions
 *
 * A dual quaternion carries a rotation and a translation in 8 floats instead of 16, and blends
 * across joints without the collapse a linear matrix blend suffers on a twisting limb
 * ([`docs/graphics/MATERIALS.md`](../../../docs/graphics/MATERIALS.md) §7). It cannot express
 * scale or shear, so the encoding is rotation plus translation: `DualQuaternion::fromMatrix()`
 * reads those out of a rigid matrix and `toMatrix()` writes them back. The blend itself is a
 * shader decision: the dual-quaternion vertex modules sum the quaternions (sign-aligned to the
 * first influence), normalise once and convert once, exactly as `DualQuaternion::toMatrix()`
 * does for a single joint.
 *
 * The three axes are independent - payload form (`SkinPaletteForm`), device binding
 * (`SkinPaletteBinding`) and whether a pass is skinned at all - and the storage buffer is
 * the default for both payload forms, exactly as it is for matrices.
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

/// @brief How one palette entry is packed for the device.
enum class SkinPaletteForm : std::uint8_t {
	/// One `mat4` per joint: 64 B, four `RGBA32F` texels (column `c` at `(c, j)`).
	Matrix,
	/// One dual quaternion per joint: 32 B, two texels (real at `(0, j)`, dual at `(1, j)`).
	DualQuaternion
};

/// @brief Which device binding a skinned pass reads its palette from.
enum class SkinPaletteBinding : std::uint8_t {
	/// The read-only storage buffer at slot 0 of set 3 - the default, for both payload forms.
	StorageBuffer,
	/// The `RGBA32F` image at @ref SkinPaletteTextureSlot, read by the vertex stage.
	Texture
};

/**
 * @brief Sampled-texture slot the texture-form palette occupies in the skinned passes.
 *
 * The forward pass's fragment stage uses slots 0..14 and 17..33, so 15 is free inside that
 * pipeline; and 15 is the last unit of the 16 a vertex stage is guaranteed (GL 3.3, GLES 3.0).
 * A vertex-stage fetch has to stay in the low units because OpenGL flattens every stage's
 * bindings into one global texture-unit namespace, while Vulkan and Direct3D keep the stages
 * apart - so "the first free unit" is a GL constraint, not a preference.
 */
inline constexpr std::uint32_t SkinPaletteTextureSlot = 15u;

/**
 * @brief One dual quaternion: the rotation quaternion and its dual part, both `xyzw`.
 *
 * `real` is a unit rotation quaternion `(x, y, z, w)` and `dual` is `0.5 * t * real` for the
 * translation `t`. The transform of a point `p` is `real p real* + 2 dual real*` for a unit
 * `real`, which is a rotation followed by a translation - no scale, no shear.
 */
struct DualQuaternion {
	/// @brief Real part: the rotation quaternion `(x, y, z, w)`.
	glm::fvec4 real { 0.0f, 0.0f, 0.0f, 1.0f };
	/// @brief Dual part `0.5 * t * real`, with `t` the translation as a scalar-less quaternion.
	glm::fvec4 dual { 0.0f };

	/**
	 * @brief Encodes the rigid part of a matrix: its rotation and its translation.
	 * @param matrix Joint matrix (`jointWorld * inverseBind`).
	 * @return The dual quaternion; the identity for a degenerate matrix.
	 *
	 * The rotation is read from the matrix's normalised basis, so a matrix carrying scale or
	 * shear is approximated by its rotation and translation - the encoding has no room for the
	 * rest. The returned rotation has `w >= 0`, so two encodings of one rotation agree in sign.
	 */
	[[nodiscard]] static MH_LOTTE_API DualQuaternion fromMatrix(const glm::mat4& matrix);

	/**
	 * @brief Decodes the rotation and the translation back into a matrix.
	 * @return The rigid matrix `[R | t]`; the identity for a degenerate quaternion.
	 *
	 * The vertex shader performs this same conversion after blending the quaternions; the
	 * formula lives in `Shaders/skin_common.hlsl`, and this function is its CPU reference.
	 */
	[[nodiscard]] MH_LOTTE_API glm::mat4 toMatrix() const;
};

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
	 * @brief Size in bytes of one joint's storage-buffer payload in @p form.
	 * @param form Matrix (64 B) or dual quaternion (32 B).
	 * @return The byte count one joint occupies.
	 */
	[[nodiscard]] static constexpr std::uint32_t payloadBytes(SkinPaletteForm form) noexcept
	{
		return form == SkinPaletteForm::DualQuaternion ? 2u * sizeof(glm::fvec4)
			: sizeof(glm::mat4);
	}

	/**
	 * @brief Width in texels of the `RGBA32F` image for @p form.
	 * @param form Matrix (4: one per column) or dual quaternion (2: real, dual).
	 * @return The image width; the height is always @ref jointCount.
	 */
	[[nodiscard]] static constexpr std::uint32_t texelWidth(SkinPaletteForm form) noexcept
	{
		return form == SkinPaletteForm::DualQuaternion ? 2u : 4u;
	}

	/**
	 * @brief The same data as bytes, for a buffer upload.
	 * @return The byte view over @ref matrices() - the matrix SSBO payload, no copy.
	 */
	[[nodiscard]] std::span<const std::byte> bytes() const noexcept;

	/**
	 * @brief The storage-buffer payload of @p form.
	 * @param form Matrix (64 B a joint) or dual quaternion (32 B a joint).
	 * @return `jointCount * payloadBytes(form)` bytes, joint after joint, owned by the caller.
	 *
	 * A matrix palette has no copy path here: @ref bytes() is the zero-copy view of it. A
	 * dual-quaternion palette needs the per-joint conversion, so it is materialised here.
	 */
	[[nodiscard]] std::vector<std::byte> payload(SkinPaletteForm form) const;

	/**
	 * @brief The palette as an `RGBA32F` image.
	 * @param form Matrix (width 4) or dual quaternion (width 2).
	 * @return `texelWidth(form) * jointCount * 4` floats; texel `(x, j)` starts at
	 *         `(j * texelWidth(form) + x) * 4`.
	 */
	[[nodiscard]] std::vector<float> texels(
		SkinPaletteForm form = SkinPaletteForm::Matrix) const;

	/**
	 * @brief The dual-quaternion encoding of every joint.
	 * @return One entry per joint, in joint order (the rigid part only; see @ref DualQuaternion).
	 */
	[[nodiscard]] std::vector<DualQuaternion> dualQuaternions() const;

  private:
	/// @brief One skinning matrix per joint.
	std::vector<glm::mat4> matrices_;
};


/**
 * @brief A palette uploaded into a storage buffer - matrices or dual quaternions.
 *
 * Owns the CPU palette (so the recorded payloads stay valid until submit) and the Kaldi buffer
 * proxy. @ref recordCreate is a one-time call; @ref recordUpdate is the per-frame one. The
 * payload's form is fixed at construction and never changes: a matrix palette uploads 64 bytes
 * a joint, a dual-quaternion palette 32.
 */
class MH_LOTTE_API UploadedSkinPalette
{
  public:
	/**
	 * @brief Constructs a palette for @p jointCount joints.
	 * @param jointCount Number of joints.
	 * @param form Payload form; matrices unless the caller opts into dual quaternions.
	 */
	explicit UploadedSkinPalette(std::uint32_t jointCount = 0,
			SkinPaletteForm form = SkinPaletteForm::Matrix);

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
	 * @brief The payload form this palette uploads.
	 * @return The form it was constructed with.
	 */
	[[nodiscard]] SkinPaletteForm form() const noexcept { return form_; }

	/**
	 * @brief Records the storage buffer creation, once.
	 * @param commands Dispatcher that receives the command.
	 */
	void recordCreate(CommandBuffer& commands);

	/**
	 * @brief Records a full upload of the current payload.
	 * @param commands Dispatcher that receives the command.
	 *
	 * Does nothing before @ref recordCreate has run. A dual-quaternion palette converts the
	 * matrices here, into a payload the object owns until the next call - the recorded pointer
	 * stays valid until submit.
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
	 * @return `jointCount * payloadBytes(form)`.
	 */
	[[nodiscard]] std::uint32_t sizeBytes() const noexcept
	{
		return static_cast<std::uint32_t>(
			cpu.jointCount() * SkinPalette::payloadBytes(form_));
	}

  private:
	/**
	 * @brief The payload bytes a create/update command points at.
	 * @return The matrix view for a matrix palette, or the owned conversion for a dual-quaternion
	 *         one.
	 */
	[[nodiscard]] const void* payloadData();

	/// @brief The CPU palette the recorded payloads point at.
	SkinPalette cpu;
	/// @brief The payload form; fixed at construction.
	SkinPaletteForm form_ = SkinPaletteForm::Matrix;
	/// @brief The dual-quaternion payload, owned so a recorded pointer survives until submit.
	std::vector<std::byte> encoded_;
	/// @brief The storage buffer, once created.
	std::optional<Buffer> buffer;
};


/**
 * @brief A palette uploaded into an `RGBA32F` texture - the fallback for devices without SSBOs.
 *
 * The same payload as @ref UploadedSkinPalette in its texel envelope: `SkinPalette::texels()`
 * gives 4 x `jointCount` texels for matrices or 2 x `jointCount` for dual quaternions.
 * @ref recordCreate is the one-time texture creation; @ref recordUpdate re-uploads the whole
 * image (a few hundred bytes) with `Texture::update2D`.
 */
class MH_LOTTE_API UploadedSkinPaletteTexture
{
  public:
	/**
	 * @brief Constructs a texture palette for @p jointCount joints.
	 * @param jointCount Number of joints; the image height.
	 * @param form Payload form; matrices unless the caller opts into dual quaternions.
	 */
	explicit UploadedSkinPaletteTexture(std::uint32_t jointCount = 0,
			SkinPaletteForm form = SkinPaletteForm::Matrix);

	/** @brief Move-constructs. */
	UploadedSkinPaletteTexture(UploadedSkinPaletteTexture&&) noexcept = default;
	/** @brief Move-assigns. */
	UploadedSkinPaletteTexture& operator=(UploadedSkinPaletteTexture&&) noexcept = default;
	/** @brief Not copyable: the texture is owned. */
	UploadedSkinPaletteTexture(const UploadedSkinPaletteTexture&) = delete;
	/** @brief Not copyable: the texture is owned. */
	UploadedSkinPaletteTexture& operator=(const UploadedSkinPaletteTexture&) = delete;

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
	 * @brief The payload form this palette uploads.
	 * @return The form it was constructed with.
	 */
	[[nodiscard]] SkinPaletteForm form() const noexcept { return form_; }

	/**
	 * @brief Image width in texels: 4 for matrices, 2 for dual quaternions.
	 * @return `SkinPalette::texelWidth(form)`.
	 */
	[[nodiscard]] std::uint16_t width() const noexcept
	{
		return static_cast<std::uint16_t>(SkinPalette::texelWidth(form_));
	}

	/**
	 * @brief Image height in texels: one row per joint.
	 * @return `jointCount`.
	 */
	[[nodiscard]] std::uint16_t height() const noexcept
	{
		return static_cast<std::uint16_t>(cpu.jointCount());
	}

	/**
	 * @brief Records the texture creation, once.
	 * @param commands Dispatcher that receives the command.
	 */
	void recordCreate(CommandBuffer& commands);

	/**
	 * @brief Records a full image upload of the current palette.
	 * @param commands Dispatcher that receives the command.
	 *
	 * Does nothing before @ref recordCreate has run.
	 */
	void recordUpdate(CommandBuffer& commands);

	/**
	 * @brief Whether the texture exists.
	 * @return True after @ref recordCreate.
	 */
	[[nodiscard]] bool isValid() const noexcept { return texture.has_value(); }

	/**
	 * @brief The palette texture handle, or zero before @ref recordCreate.
	 * @return The Kaldi handle the skinned draw binds at @ref SkinPaletteTextureSlot.
	 */
	[[nodiscard]] Kld::HandleId textureHandle() const noexcept
	{
		return texture.has_value() ? texture->id() : 0;
	}

  private:
	/// @brief The CPU palette the texels are derived from.
	SkinPalette cpu;
	/// @brief The payload form; fixed at construction.
	SkinPaletteForm form_ = SkinPaletteForm::Matrix;
	/// @brief The last uploaded image, owned so a recorded pointer survives until submit.
	std::vector<float> texels_;
	/// @brief The texture, once created.
	std::optional<Texture> texture;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTESKINPALETTE_HPP
