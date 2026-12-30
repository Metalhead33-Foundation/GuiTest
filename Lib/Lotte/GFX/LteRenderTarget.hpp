#ifndef LTERENDERTARGET_HPP
#define LTERENDERTARGET_HPP
/**
 * @file LteRenderTarget.hpp
 * @brief A colour (and optional depth) image plus the framebuffer and the scoped pass over it.
 *
 * `RenderTargetDescription::extraColorFormats` adds attachments 1..N for MRT; the HDR scene
 * target uses attachment 1 for its world-space geometric normal and attachment 2 for ambient/
 * indirect-only radiance. This is seam §3.2 of `docs/graphics/RENDERING_ROADMAP.md`: `OpBeginRenderPass` has always
 * existed in the HAL, but nothing in Lotte owned the *resources* a pass renders into, so a 3D
 * renderer had nowhere to begin. A `RenderTarget` is that ownership - the images, the
 * framebuffer that binds them, and the pass that brackets the draws - and a `RenderPassScope`
 * is the RAII bracket itself.
 *
 * @section lte_render_target_lifetime Lifetime: read this before using one
 *
 * Kaldi's command payloads hold **pointers**, not copies, and three are involved here. Two of
 * them are pinned by `ResourceFactory::retain()` until the next submission - the
 * `FramebufferAttachment` array and the per-pass `RenderPassColorAttachment`/descriptor pair -
 * so a `RenderTarget` may be destroyed and a `RenderPassScope` may be dropped on the spot
 * without leaving a dangling pointer in the batch. The third is the images themselves, which
 * the factory's proxies destroy through recorded destroy commands.
 *
 * That is the whole reason `retain()` is in the picture: a descriptor that lived in the scope
 * would be correct only for callers who keep the scope alive until submission, which is exactly
 * the kind of rule that survives until the first refactor.
 *
 * @section lte_render_target_sampling Is the colour output sampleable?
 *
 * The image is created with `IMAGE_USAGE_COLOR_ATTACHMENT` and, when
 * `sampleable` is set, `IMAGE_USAGE_SAMPLED`, so the backend is told
 * both intents up front. Whether a *sampled* binding reaches an image handle is a pipeline
 * question the backends answer differently; this class records the intent and does not pretend
 * to be a texture.
 *
 * @section lte_render_target_storage Compute-written targets
 *
 * A pass with no rasterizer state - a compute pass writing a storage image - does not own a
 * framebuffer or a render pass. `StorageTarget` is the other half of this seam: an image created
 * with `IMAGE_USAGE_STORAGE | IMAGE_USAGE_SAMPLED`, bound through `Image::bindStorage` and read
 * back as an ordinary sampled texture by the next pass. `recordImageBarrier` records the one HAL
 * dependency such a write needs (`OpImageBarrier`, with the compute stage and shader-access
 * masks); OpenGL's dispatcher already inserts a conservative barrier after every dispatch and
 * Direct3D 12 transitions on the bind, but Vulkan keeps every image in `GENERAL` and needs the
 * explicit dependency. A compute result that a fragment pass samples is therefore a
 * `StorageTarget`; a fragment result is still a `RenderTarget`.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Kaldi/KaldiOperation.hpp>
#include <glm/glm.hpp>
#include <array>
#include <memory>
#include <cstdint>
#include <optional>
#include <vector>

namespace Lotte {
namespace Gfx {

/**
 * @brief True when @p format carries a stencil aspect (`DEPTH24_STENCIL8`, `DEPTH32F_STENCIL8`, `STENCIL_INDEX8`).
 * @param format Texture format to inspect.
 * @return True if the format contains a stencil component.
 */
[[nodiscard]] MH_LOTTE_API bool textureFormatHasStencil(Kld::TextureFormat format) noexcept;

/**
 * @brief Selects the Kaldi framebuffer attachment role matching @p format.
 * @param format Depth, stencil, or combined depth-stencil format.
 * @return `DepthStencil` for combined formats, `Stencil` for stencil-only formats, else `Depth`.
 */
[[nodiscard]] MH_LOTTE_API Kld::FramebufferAttachmentRole depthAttachmentRoleFor(
		Kld::TextureFormat format) noexcept;

/** @brief Everything a render target needs to know at creation time. */
struct RenderTargetDescription {
	/** @brief Width in pixels; must be non-zero. */
	std::uint16_t width = 0;
	/** @brief Height in pixels; must be non-zero. */
	std::uint16_t height = 0;
	/** @brief Colour attachment format; `RGBA16F` is what an HDR chain starts with. */
	Kld::TextureFormat colorFormat = Kld::TextureFormat::RGBA8U;
	/**
	 * @brief Additional colour attachment formats (MRT).
	 *
	 * Entry 0 is always @ref colorFormat; each entry here becomes attachment 1, 2, ... in order.
	 * A normal/depth prepass or a deferred G-buffer uses these for its extra channels.
	 */
	std::vector<Kld::TextureFormat> extraColorFormats;
	/// @brief Clear colours for the extra attachments; missing entries clear to transparent black.
	std::vector<glm::fvec4> extraClearColors;
	/** @brief Mip levels for the colour image; one unless the target is also a source. */
	std::uint8_t mipLevels = 1;
	/** @brief Declare the colour image sampleable (`IMAGE_USAGE_SAMPLED`). */
	bool sampleable = true;
	/**
	 * @brief Multisample count for the attachment images.
	 *
	 * `1` keeps the ordinary single-sample target. A power-of-two value in `2..64` creates
	 * multisampled colour (and, when @ref depth is set, depth) images for the framebuffer and a
	 * single-sample resolve image per colour attachment; call @ref RenderTarget::resolve after
	 * the pass to copy the colour samples into those resolve images.
	 *
	 * External depth is refused for multisampled targets because Kaldi cannot query the sample
	 * count of a caller-owned image and Vulkan requires every framebuffer attachment to agree.
	 * Depth is resolved too when present: @ref RenderTarget::resolve records a whole-subresource
	 * depth resolve into the single-sample @ref RenderTarget::depthImage(), while
	 * @ref RenderTarget::multisampledDepthImage() stays the render attachment.
	 */
	std::uint8_t samples = 1;
	/**
	 * @brief Declare the colour images storage-writable (`IMAGE_USAGE_STORAGE`).
	 *
	 * A framebuffer effect is a compute pass, and a compute pass writes a storage image; the
	 * result must still be readable by the next pass as a sampled texture. The flag defaults to
	 * true so a pass can write any colour target through @ref RenderTarget::bindStorage without
	 * per-target bookkeeping; depth images are never storage. Backends that follow Vulkan's
	 * per-format feature tables may strip the usage for a format that cannot be a storage image.
	 */
	bool storage = true;
	/** @brief Create a depth attachment. */
	bool depth = true;
	/**
	 * @brief Optional externally owned colour images to attach instead of creating them.
	 *
	 * Entry `i` corresponds to attachment `i` (`0` is @ref colorFormat, `1..N` are
	 * @ref extraColorFormats). A zero entry (or an index past the end) keeps owned creation.
	 * A non-zero handle attaches the caller's image as that attachment without owning or
	 * destroying it, allowing a pass to share an attachment created by an earlier target
	 * (e.g. `DeferredPass::litTarget()` sharing the G-buffer's normal image). Disallowed when
	 * @ref samples is greater than 1.
	 */
	std::vector<Kld::HandleId> externalColors;
	/**
	 * @brief Externally owned depth image to attach instead of creating one.
	 *
	 * `0` (the default) keeps the owned-depth behaviour: a fresh depth image is created when
	 * @ref depth is set. A non-zero handle attaches the caller's image as this target's depth
	 * attachment - the target does not own or destroy it - which is how a pass depth-tests
	 * against a buffer another pass already filled. The WBOIT emit stage is the first user: its
	 * accumulation/revealage targets share the opaque scene's depth so transparent fragments
	 * behind opaque geometry are rejected. @ref depth is implied when this is non-zero, and
	 * @ref RenderTarget::depthImage stays invalid because the image is not owned here.
	 */
	Kld::HandleId externalDepth = 0;
	/** @brief Depth attachment format; ignored when @ref depth is false. */
	Kld::TextureFormat depthFormat = Kld::TextureFormat::DEPTH_COMPONENT24;
	/** @brief Clear colour used by @ref RenderPassOptions defaults. */
	glm::fvec4 clearColor { 0.0f, 0.0f, 0.0f, 1.0f };
	/** @brief Depth clear value used by @ref RenderPassOptions defaults. */
	float clearDepth = 1.0f;
	/** @brief Stencil clear value used by @ref RenderPassOptions defaults. */
	std::uint32_t clearStencil = 0;
};

/** @brief Per-pass choices; the defaults come from the description. */
struct RenderPassOptions {
	/** @brief Discard the previous colour contents and clear. */
	bool clearColor = true;
	/** @brief Discard the previous depth/stencil contents and clear. */
	bool clearDepth = true;
	/**
	 * @brief Store the colour attachments when the pass ends.
	 *
	 * `false` records `AttachmentStoreOp::DontCare`: the attachment is undefined after the
	 * pass, which is the only way to tell an explicit or tile-based backend that the write-back
	 * can be skipped. Set it only when nothing reads the attachment afterwards - a later pass
	 * that loads it would read garbage.
	 */
	bool storeColor = true;
	/**
	 * @brief Store the depth/stencil attachment when the pass ends; `false` is `DontCare`.
	 *
	 * Same contract as @ref storeColor - for a pass that never writes depth and whose depth
	 * attachment is reloaded by a following pass, the store has to stay on.
	 */
	bool storeDepth = true;
	/**
	 * @brief Discard and clear the stencil attachment; when unset, inherits @ref clearDepth.
	 *
	 * Decoupling stencil from depth lets callers clear depth while preserving an existing stencil
	 * mask, or clear stencil once and preserve it across later passes.
	 */
	std::optional<bool> clearStencil;
	/**
	 * @brief Store the stencil attachment when the pass ends; when unset, inherits @ref storeDepth.
	 */
	std::optional<bool> storeStencil;
	/**
	 * @brief Per-pass depth clear value override; when unset, uses `RenderTargetDescription::clearDepth`.
	 */
	std::optional<float> clearDepthValue;
	/**
	 * @brief Per-pass stencil clear value override; when unset, uses `RenderTargetDescription::clearStencil`.
	 */
	std::optional<std::uint32_t> clearStencilValue;
};

/**
 * @brief One subpass of a multi-subpass pass over a @ref RenderTarget.
 *
 * Colour attachments are named by their index in the target: `0` is the primary colour image, the
 * following ones are `extraColorFormats` in order. A subpass writes only the attachments it names;
 * the pass's clear still happens once, when it begins, so a later subpass sees what the earlier
 * one wrote. A subpass with `usesDepthStencil == false` does not attach the depth image - the
 * backends that cannot detach it (OpenGL) leave it bound and expect the subpass's depth state off.
 */
struct RenderSubpassDescription {
	/** @brief Colour attachment indices this subpass writes; null with a zero count writes none. */
	const std::uint32_t* colorAttachmentIndices = nullptr;
	/** @brief Number of entries in @ref colorAttachmentIndices. */
	std::uint32_t colorAttachmentCount = 0;
	/** @brief True when the subpass uses the target's depth attachment. */
	bool usesDepthStencil = true;
	/** @brief Colour attachment indices read tile-locally as input attachments in this subpass. */
	std::vector<std::uint32_t> inputAttachments;
};

class RenderTarget;

/**
 * @brief The open render pass: records `EndRenderPass` when it goes out of scope.
 *
 * Move-only. It owns the descriptor and the attachment array the recorded commands point at,
 * so it must outlive submission (see the file comment).
 */
class MH_LOTTE_API RenderPassScope {
public:
	/** @brief Ends the pass if it is still open. */
	~RenderPassScope();

	RenderPassScope(const RenderPassScope&) = delete;
	RenderPassScope& operator=(const RenderPassScope&) = delete;
	RenderPassScope(RenderPassScope&& other) noexcept;
	RenderPassScope& operator=(RenderPassScope&& other) noexcept;

	/** @brief True when the pass was recorded and has not been ended yet. */
	[[nodiscard]] bool isOpen() const noexcept { return open_; }
	/** @brief Ends the pass early; the destructor then does nothing. */
	void end();
	/**
	 * @brief Records `NextSubpass`: the draws after it belong to the next subpass of the pass.
	 *
	 * A pass begun without a subpass list has no next subpass; the backends report the invalid
	 * command rather than guessing, so a caller pairs this with a `beginPass` that passed one.
	 */
	void nextSubpass();

private:
	friend class RenderTarget;
	explicit RenderPassScope(CommandBuffer& commands);

	CommandBuffer* commands_ = nullptr;
	bool open_ = false;
};

/**
 * @brief A colour (and optional depth) image, its framebuffer, and the pass over it.
 *
 * Move-only: the proxies own Kaldi handles and record their own destroy commands.
 */
class MH_LOTTE_API RenderTarget {
public:
	/** @brief Creates an empty, invalid target. */
	RenderTarget();
	~RenderTarget();

	RenderTarget(const RenderTarget&) = delete;
	RenderTarget& operator=(const RenderTarget&) = delete;
	RenderTarget(RenderTarget&&) noexcept;
	RenderTarget& operator=(RenderTarget&&) noexcept;

	/**
	 * @brief Creates the images and the framebuffer.
	 * @param factory Factory that records every create/destroy command.
	 * @param description Extents, formats and clear values.
	 * @return The target.
	 * @throws std::invalid_argument When the description has zero extents.
	 */
	static RenderTarget create(ResourceFactory& factory,
							   const RenderTargetDescription& description);

	/** @brief True when the colour image and the framebuffer exist. */
	[[nodiscard]] bool isValid() const noexcept
	{
		return framebuffer_.id() != 0 && !colors_.empty() && colorImageHandle(0) != 0;
	}
	/** @brief Width in pixels. */
	[[nodiscard]] std::uint16_t width() const noexcept { return width_; }
	/** @brief Height in pixels. */
	[[nodiscard]] std::uint16_t height() const noexcept { return height_; }
	/** @brief Number of colour attachments (1 for a normal target, more for MRT). */
	[[nodiscard]] std::size_t colorAttachmentCount() const noexcept { return colors_.size(); }
	/** @brief Sample count of the attachment images (1 for a single-sample target). */
	[[nodiscard]] std::uint8_t samples() const noexcept { return description_.samples; }
	/** @brief True when the target renders into multisampled attachments. */
	[[nodiscard]] bool isMultisampled() const noexcept { return description_.samples > 1; }
	/** @brief True when the target has a depth/stencil attachment format carrying stencil bits. */
	[[nodiscard]] bool hasStencil() const noexcept
	{
		return description_.depth && textureFormatHasStencil(description_.depthFormat);
	}
	/**
	 * @brief Colour attachment @p index; index 0 is the primary colour image.
	 *
	 * For a multisampled target this is the single-sample resolve image that @ref resolve fills;
	 * the multisampled attachment is available through @ref multisampledColorImage.
	 */
	[[nodiscard]] const Image& colorImage(std::size_t index = 0) const noexcept
	{
		return colors_[index];
	}
	/**
	 * @brief The handle of colour attachment @p index, whether owned or supplied via
	 *        @ref RenderTargetDescription::externalColors.
	 */
	[[nodiscard]] Kld::HandleId colorImageHandle(std::size_t index = 0) const noexcept
	{
		if (index < colors_.size() && colors_[index].id() != 0) {
			return colors_[index].id();
		}
		return index < description_.externalColors.size()
			? description_.externalColors[index] : Kld::HandleId(0);
	}
	/**
	 * @brief The multisampled colour attachment @p index, or @ref colorImage when the target is
	 *        single-sample.
	 */
	[[nodiscard]] const Image& multisampledColorImage(std::size_t index = 0) const noexcept
	{
		return multisampledColors_.empty() ? colors_[index] : multisampledColors_[index];
	}
	/**
	 * @brief The owned depth attachment image, or an invalid one when depth is disabled or
	 *        supplied externally through @ref RenderTargetDescription::externalDepth.
	 *
	 * On a multisampled target this is the single-sample resolve image that @ref resolve fills;
	 * the multisampled attachment is available through @ref multisampledDepthImage.
	 */
	[[nodiscard]] const Image& depthImage() const noexcept
	{
		return resolvedDepth_.id() != 0 ? resolvedDepth_ : depth_;
	}
	/**
	 * @brief The multisampled depth attachment, or @ref depthImage when the target is
	 *        single-sample.
	 */
	[[nodiscard]] const Image& multisampledDepthImage() const noexcept
	{
		return resolvedDepth_.id() != 0 ? depth_ : depthImage();
	}
	/** @brief The framebuffer handle a pass names. */
	[[nodiscard]] Kld::HandleId framebuffer() const noexcept { return framebuffer_.id(); }
	/** @brief The description the target was created from. */
	[[nodiscard]] const RenderTargetDescription& description() const noexcept
	{
		return description_;
	}

	/**
	 * @brief Records `BeginRenderPass` and returns the bracket.
	 * @param commands Dispatcher that receives the commands.
	 * @param options Per-pass clear choices; the values come from the description.
	 * @param subpasses Subpass list; empty is the classic single subpass over every colour
	 *        attachment, and @ref RenderPassScope::nextSubpass walks a non-empty list.
	 * @return A scope that records `EndRenderPass` when destroyed.
	 * @throws std::logic_error When the target is invalid, or a subpass names a colour attachment
	 *         the target does not have.
	 *
	 * The pass begins with a scissor covering the whole framebuffer, so a clip rectangle left
	 * over from another pass (the GUI renderer's widgets, the text pass) cannot clip this
	 * target's clear or its draws.
	 */
	[[nodiscard]] RenderPassScope beginPass(CommandBuffer& commands,
											const RenderPassOptions& options = {},
											std::span<const RenderSubpassDescription> subpasses = {}) const;

	/**
	 * @brief Records `BindStorageImage` for colour attachment @p colorIndex at @p slot.
	 * @param commands Dispatcher that receives the command.
	 * @param slot Storage-image slot the shader declares.
	 * @param access Access the shader will use; `WriteOnly` for a compute destination.
	 * @param colorIndex Which colour attachment to bind; 0 is the primary colour image.
	 * @throws std::logic_error When the target is invalid, @p colorIndex is out of range, or the
	 *         target was created with `storage == false`.
	 */
	void bindStorage(CommandBuffer& commands, std::uint32_t slot,
			Kld::StorageAccess access = Kld::StorageAccess::WriteOnly,
			std::size_t colorIndex = 0) const;

	/**
	 * @brief Resolves every multisampled colour attachment into its single-sample image.
	 * @param commands Dispatcher that receives one `ResolveImage2D` per colour attachment.
	 *
	 * Call after the render pass has ended (the backend may end an active pass itself before
	 * resolving). A single-sample target records nothing. Colour attachments resolve through
	 * their single-sample images; an owned depth attachment resolves through `depthImage()`.
	 */
	void resolve(CommandBuffer& commands) const;

private:
	RenderTargetDescription description_;
	std::uint16_t width_ = 0;
	std::uint16_t height_ = 0;
	Image depth_;
	Image resolvedDepth_;
	std::vector<Image> colors_;
	std::vector<Image> multisampledColors_;
	Framebuffer framebuffer_;
	// Shared and retained by the factory: `CreateFramebuffer` keeps this pointer, so the array
	// has to survive both the move of the target and the target's own destruction.
	std::shared_ptr<std::vector<Kld::FramebufferAttachment> > attachments_;
	ResourceFactory* factory_ = nullptr;
	std::uint32_t attachmentCount_ = 0;
};

/** @brief Everything a storage-image target needs to know at creation time. */
struct StorageTargetDescription {
	/** @brief Width in pixels; must be non-zero. */
	std::uint16_t width = 0;
	/** @brief Height in pixels; must be non-zero. */
	std::uint16_t height = 0;
	/** @brief Texel format; `RGBA16F` for an HDR chain. */
	Kld::TextureFormat format = Kld::TextureFormat::RGBA16F;
	/** @brief Mip levels; one for a compute target that is only written and sampled at level 0. */
	std::uint8_t mipLevels = 1;
};

/**
 * @brief An image a compute pass writes and a later pass samples.
 *
 * Move-only, like `RenderTarget`: the image proxy owns its Kaldi handle and records its own
 * destroy command. Created with `IMAGE_USAGE_STORAGE | IMAGE_USAGE_SAMPLED`, so it can be bound
 * with @ref bindStorage and also bound as a sampled texture by any later pass.
 */
class MH_LOTTE_API StorageTarget {
public:
	/** @brief Creates an empty, invalid target. */
	StorageTarget();
	~StorageTarget();
	StorageTarget(const StorageTarget&) = delete;
	StorageTarget& operator=(const StorageTarget&) = delete;
	StorageTarget(StorageTarget&&) noexcept;
	StorageTarget& operator=(StorageTarget&&) noexcept;

	/**
	 * @brief Creates the storage image.
	 * @param factory Factory that records every create/destroy command.
	 * @param description Extents, format and mip count.
	 * @return The target.
	 * @throws std::invalid_argument When the description has zero extents.
	 */
	static StorageTarget create(ResourceFactory& factory,
			const StorageTargetDescription& description);

	/** @brief True when the image handle exists. */
	[[nodiscard]] bool isValid() const noexcept { return image_.id() != 0; }
	/** @brief Width in pixels. */
	[[nodiscard]] std::uint16_t width() const noexcept { return width_; }
	/** @brief Height in pixels. */
	[[nodiscard]] std::uint16_t height() const noexcept { return height_; }
	/** @brief Texel format. */
	[[nodiscard]] Kld::TextureFormat format() const noexcept { return format_; }
	/** @brief The image proxy, for a sampled binding or a handle. */
	[[nodiscard]] const Image& image() const noexcept { return image_; }
	/** @brief The image handle, for `BindTexture` and `recordImageBarrier`. */
	[[nodiscard]] Kld::HandleId imageHandle() const noexcept { return image_.id(); }

	/**
	 * @brief Records `BindStorageImage` for this target at @p slot.
	 * @param slot Storage-image slot the shader declares.
	 * @param access Access the shader will use; `WriteOnly` for a destination.
	 * @throws std::logic_error When the target is invalid.
	 */
	void bindStorage(std::uint32_t slot, Kld::StorageAccess access = Kld::StorageAccess::ReadWrite) const;

private:
	std::uint16_t width_ = 0;
	std::uint16_t height_ = 0;
	Kld::TextureFormat format_ = Kld::TextureFormat::RGBA16F;
	Image image_;
};

/** @brief Everything a storage-array target needs to know at creation time. */
struct StorageTextureArrayDescription {
	/** @brief Slice width in texels; must be non-zero. */
	std::uint16_t width = 0;
	/** @brief Slice height in texels; must be non-zero. */
	std::uint16_t height = 0;
	/** @brief Array layers; at least one. */
	std::uint16_t layers = 1;
	/** @brief Texel format; `RGBA32F` for a field a compute pass writes and a shader reads. */
	Kld::TextureFormat format = Kld::TextureFormat::RGBA32F;
	/** @brief Mip levels; one for a compute target that is only written and sampled at level 0. */
	std::uint8_t mipLevels = 1;
};

/**
 * @brief A 2D array texture a compute pass writes and a later pass samples as `Texture2DArray`.
 *
 * The array form of `StorageTarget`: created through `ResourceFactory::createTexture2DArray`
 * with `IMAGE_USAGE_STORAGE | IMAGE_USAGE_SAMPLED`, so @ref bindStorage binds the whole array as
 * `RWTexture2DArray` (one dispatch writes every layer), @ref bindStorageMip selects one mip of
 * the layered array and @ref bindStorageLayer binds one slice as `RWTexture2D`; the same handle
 * is sampled by the next pass with `BindTexture{..., TextureBindingType::ArrayTexture2D}`.
 *
 * @section lte_storage_texture_array_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the create/destroy command | `KldOopDetail::createTexture2DArray` through `ResourceFactory` | a second array proxy |
 * | the storage binding op | `BindStorageImage` with `layer`/`layered` (Kaldi) | a per-layer texture set |
 * | the barrier | `recordImageBarrier` on the texture handle | a second barrier path |
 */
class MH_LOTTE_API StorageTextureArray {
public:
	StorageTextureArray();
	~StorageTextureArray();
	StorageTextureArray(const StorageTextureArray&) = delete;
	StorageTextureArray& operator=(const StorageTextureArray&) = delete;
	StorageTextureArray(StorageTextureArray&&) noexcept;
	StorageTextureArray& operator=(StorageTextureArray&&) noexcept;

	/**
	 * @brief Creates the array texture.
	 * @param factory Factory that records every create/destroy command.
	 * @param description Extents, layers, format and mip count.
	 * @throws std::invalid_argument When an extent or the layer count is zero.
	 */
	[[nodiscard]] static StorageTextureArray create(ResourceFactory& factory,
			const StorageTextureArrayDescription& description);

	/** @brief True when the texture handle exists. */
	[[nodiscard]] bool isValid() const noexcept { return texture_.id() != 0; }
	/** @brief Slice width in texels. */
	[[nodiscard]] std::uint16_t width() const noexcept { return width_; }
	/** @brief Slice height in texels. */
	[[nodiscard]] std::uint16_t height() const noexcept { return height_; }
	/** @brief Array layer count. */
	[[nodiscard]] std::uint16_t layers() const noexcept { return layers_; }
	/** @brief Texel format. */
	[[nodiscard]] Kld::TextureFormat format() const noexcept { return format_; }
	/** @brief The texture handle, for `BindTexture{ArrayTexture2D}` and `recordImageBarrier`. */
	[[nodiscard]] Kld::HandleId imageHandle() const noexcept { return texture_.id(); }

	/**
	 * @brief Records `GenerateTextureMipmaps` for the whole array (level 0 to the last level).
	 *
	 * The array must have been created with more than one mip level; a sampler with a mipmap
	 * filter then reads the filtered levels, which is what keeps a compute-written field from
	 * aliasing when the vertex or fragment stage samples it finer than its texel grid.
	 * @throws std::logic_error When the target is invalid.
	 */
	void generateMipmaps() const;

	/**
	 * @brief Binds the whole array as a layered storage image (`RWTexture2DArray`).
	 * @param slot Storage-image slot the shader declares.
	 * @param access Access the shader will use; `ReadWrite` for a target read back as well.
	 * @throws std::logic_error When the target is invalid.
	 */
	void bindStorage(std::uint32_t slot,
			Kld::StorageAccess access = Kld::StorageAccess::ReadWrite) const;
	/**
	 * @brief Binds one mip level of the whole array as a layered storage image.
	 * @param slot Storage-image slot the shader declares.
	 * @param mipLevel Mip level to bind; must be below the created mip count.
	 * @param access Access the shader will use.
	 * @throws std::logic_error When the target is invalid.
	 * @throws std::invalid_argument When @p mipLevel is outside the created chain.
	 */
	void bindStorageMip(std::uint32_t slot, std::uint8_t mipLevel,
			Kld::StorageAccess access = Kld::StorageAccess::WriteOnly) const;
	/**
	 * @brief Binds one 2D slice as a storage image (`RWTexture2D`).
	 * @param slot Storage-image slot the shader declares.
	 * @param layer Slice index; must be below @ref layers.
	 * @param access Access the shader will use.
	 * @throws std::logic_error When the target is invalid.
	 * @throws std::invalid_argument When @p layer is outside the array.
	 */
	void bindStorageLayer(std::uint32_t slot, std::uint16_t layer,
			Kld::StorageAccess access = Kld::StorageAccess::ReadWrite) const;

private:
	std::uint16_t width_ = 0;
	std::uint16_t height_ = 0;
	std::uint16_t layers_ = 0;
	std::uint8_t mipLevels_ = 1;
	Kld::TextureFormat format_ = Kld::TextureFormat::RGBA32F;
	Lotte::Texture texture_;
};

/** @brief Everything a storage 3D texture needs to know at creation time. */
struct StorageTexture3DDescription {
	/** @brief Volume width in voxels; must be non-zero. */
	std::uint16_t width = 0;
	/** @brief Volume height in voxels; must be non-zero. */
	std::uint16_t height = 0;
	/** @brief Volume depth in voxels; must be non-zero. */
	std::uint16_t depth = 0;
	/** @brief Voxel format; `RGBA16F` for a compute-written volume sampled in the composite. */
	Kld::TextureFormat format = Kld::TextureFormat::RGBA16F;
};

/**
 * @brief A 3D texture a compute pass writes as `RWTexture3D` and a later pass samples as
 *        `Texture3D`.
 *
 * The volume form of `StorageTarget`: created through `ResourceFactory::createTexture3D` with
 * `IMAGE_USAGE_STORAGE | IMAGE_USAGE_SAMPLED`, so @ref bindStorage binds the whole volume as
 * `RWTexture3D` and the same handle is sampled with `BindTexture{..., TextureBindingType::
 * Texture3D}`. `OpCreateTexture3D::usage` is the backend capability this wrapper records;
 * `bindStorage` uses mip 0 because `OpCreateTexture3D` carries no explicit mip-level count.
 *
 * @section lte_storage_texture3d_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the create/destroy command | `KldOopDetail::createTexture3D` through `ResourceFactory` | a second 3D texture proxy |
 * | the storage binding op | `BindStorageImage` on the texture handle | a separate compute-image handle |
 * | the barrier | `recordImageBarrier` on the texture handle | a second barrier path |
 * | the sampled read | `TextureBindingType::Texture3D` and the existing sampler | a second 3D sampling path |
 */
class MH_LOTTE_API StorageTexture3D {
public:
	StorageTexture3D();
	~StorageTexture3D();
	StorageTexture3D(const StorageTexture3D&) = delete;
	StorageTexture3D& operator=(const StorageTexture3D&) = delete;
	StorageTexture3D(StorageTexture3D&&) noexcept;
	StorageTexture3D& operator=(StorageTexture3D&&) noexcept;

	/**
	 * @brief Creates the 3D storage texture.
	 * @param factory Factory that records every create/destroy command.
	 * @param description Extents and voxel format.
	 * @throws std::invalid_argument When any extent is zero.
	 */
	[[nodiscard]] static StorageTexture3D create(ResourceFactory& factory,
			const StorageTexture3DDescription& description);

	/** @brief True when the texture handle exists. */
	[[nodiscard]] bool isValid() const noexcept { return texture_.id() != 0; }
	/** @brief Volume width in voxels. */
	[[nodiscard]] std::uint16_t width() const noexcept { return width_; }
	/** @brief Volume height in voxels. */
	[[nodiscard]] std::uint16_t height() const noexcept { return height_; }
	/** @brief Volume depth in voxels. */
	[[nodiscard]] std::uint16_t depth() const noexcept { return depth_; }
	/** @brief Voxel format. */
	[[nodiscard]] Kld::TextureFormat format() const noexcept { return format_; }
	/** @brief The texture handle, for `BindTexture{Texture3D}` and `recordImageBarrier`. */
	[[nodiscard]] Kld::HandleId imageHandle() const noexcept { return texture_.id(); }

	/**
	 * @brief Records `BindStorageImage` for the whole volume as `RWTexture3D`.
	 * @param slot Storage-image slot the shader declares.
	 * @param access Access the shader will use.
	 * @throws std::logic_error When the target is invalid.
	 */
	void bindStorage(std::uint32_t slot,
			Kld::StorageAccess access = Kld::StorageAccess::WriteOnly) const;

private:
	std::uint16_t width_ = 0;
	std::uint16_t height_ = 0;
	std::uint16_t depth_ = 0;
	Kld::TextureFormat format_ = Kld::TextureFormat::RGBA16F;
	Lotte::Texture texture_;
};

/**
 * @brief Records one explicit image dependency (`OpImageBarrier`).
 * @param commands Dispatcher that receives the command.
 * @param image Image handle to synchronise.
 * @param oldState State the image is leaving; documentation for backends that track it.
 * @param newState State the image is entering.
 * @param sourceStages `Kld::PIPELINE_STAGE_*` bitmask that produced the write.
 * @param destinationStages `Kld::PIPELINE_STAGE_*` bitmask that consumes it.
 * @param sourceAccess `Kld::ACCESS_*` bitmask of the write.
 * @param destinationAccess `Kld::ACCESS_*` bitmask of the read.
 *
 * The command is a memory dependency, not a layout change: every backend keeps its images in one
 * general layout. OpenGL's dispatcher already inserts `glMemoryBarrier` after a dispatch, and
 * Direct3D 12 transitions on the bind, so this is what makes a compute write visible to a
 * following compute or fragment read on Vulkan without relying on those backends' shortcuts.
 */
MH_LOTTE_API void recordImageBarrier(CommandBuffer& commands, Kld::HandleId image,
		Kld::ResourceState oldState, Kld::ResourceState newState,
		std::uint32_t sourceStages, std::uint32_t destinationStages,
		std::uint32_t sourceAccess, std::uint32_t destinationAccess);

/**
 * @brief Records one compute write binding (`BindStorageImage`) for an image handle.
 * @param commands Dispatcher that receives the command.
 * @param image Image handle; it must have been created with storage usage.
 * @param slot Storage-image slot the shader declares.
 * @param access Access the shader will use; `WriteOnly` for a destination.
 */
MH_LOTTE_API void recordBindStorageImage(CommandBuffer& commands, Kld::HandleId image,
		std::uint32_t slot, Kld::StorageAccess access = Kld::StorageAccess::WriteOnly);

/**
 * @brief Records one compute write binding (`BindStorageImage`) of an array texture.
 * @param commands Dispatcher that receives the command.
 * @param image Texture handle; an array needs `IMAGE_USAGE_STORAGE`.
 * @param slot Storage-image slot the shader declares.
 * @param layer Slice bound when @p layered is false; ignored when it is true.
 * @param layered True to bind the whole array as `RWTexture2DArray`, false for `RWTexture2D`.
 * @param access Access the shader will use.
 */
MH_LOTTE_API void recordBindStorageImage(CommandBuffer& commands, Kld::HandleId image,
		std::uint32_t slot, std::uint16_t layer, bool layered,
		Kld::StorageAccess access = Kld::StorageAccess::WriteOnly);

} // namespace Gfx
} // namespace Lotte

#endif // LTERENDERTARGET_HPP
