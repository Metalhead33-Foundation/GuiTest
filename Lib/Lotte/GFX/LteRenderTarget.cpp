#include <Lotte/GFX/LteRenderTarget.hpp>
#include <stdexcept>
#include <utility>

namespace Lotte {
namespace Gfx {

bool textureFormatHasStencil(Kld::TextureFormat format) noexcept
{
	switch (format) {
		case Kld::TextureFormat::DEPTH24_STENCIL8:
		case Kld::TextureFormat::DEPTH32F_STENCIL8:
		case Kld::TextureFormat::STENCIL_INDEX8:
			return true;
		default:
			return false;
	}
}

Kld::FramebufferAttachmentRole depthAttachmentRoleFor(Kld::TextureFormat format) noexcept
{
	switch (format) {
		case Kld::TextureFormat::DEPTH24_STENCIL8:
		case Kld::TextureFormat::DEPTH32F_STENCIL8:
			return Kld::FramebufferAttachmentRole::DepthStencil;
		case Kld::TextureFormat::STENCIL_INDEX8:
			return Kld::FramebufferAttachmentRole::Stencil;
		default:
			return Kld::FramebufferAttachmentRole::Depth;
	}
}

RenderPassScope::RenderPassScope(CommandBuffer& commands)
	: commands_(&commands)
	, open_(true)
{
}

RenderPassScope::~RenderPassScope()
{
	end();
}

RenderPassScope::RenderPassScope(RenderPassScope&& other) noexcept
	: commands_(std::exchange(other.commands_, nullptr))
	, open_(std::exchange(other.open_, false))
{
}

RenderPassScope& RenderPassScope::operator=(RenderPassScope&& other) noexcept
{
	if (this != &other) {
		end();
		commands_ = std::exchange(other.commands_, nullptr);
		open_ = std::exchange(other.open_, false);
	}
	return *this;
}

void RenderPassScope::end()
{
	if (!open_ || commands_ == nullptr)
		return;
	KldOopDetail::endRenderPass(*commands_);
	open_ = false;
}

void RenderPassScope::nextSubpass()
{
	if (!open_ || commands_ == nullptr)
		return;
	KldOopDetail::nextSubpass(*commands_);
}

RenderTarget::RenderTarget() = default;
RenderTarget::~RenderTarget() = default;
RenderTarget::RenderTarget(RenderTarget&&) noexcept = default;
RenderTarget& RenderTarget::operator=(RenderTarget&&) noexcept = default;

RenderTarget RenderTarget::create(ResourceFactory& factory,
								  const RenderTargetDescription& description)
{
	if (description.width == 0 || description.height == 0) {
		throw std::invalid_argument("RenderTarget: zero extents");
	}
	const std::uint8_t samples = description.samples;
	if (samples == 0
		|| (samples > 1 && ((samples & (samples - 1)) != 0 || samples > 64))) {
		throw std::invalid_argument(
			"RenderTarget: samples must be 1 or a power of two in 2..64");
	}
	const bool multisampled = samples > 1;
	if (multisampled && description.externalDepth != 0) {
		throw std::invalid_argument(
			"RenderTarget: an external depth image cannot be attached to a multisampled target");
	}
	if (multisampled) {
		for (const Kld::HandleId externalColor : description.externalColors) {
			if (externalColor != 0) {
				throw std::invalid_argument(
					"RenderTarget: external colour images cannot be attached to a multisampled target");
			}
		}
	}
	if (multisampled && description.mipLevels > 1) {
		throw std::invalid_argument(
			"RenderTarget: a multisampled target cannot have mip levels");
	}
	RenderTarget target;
	target.factory_ = &factory;
	// An external depth image implies depth testing even when `depth` was left at its default
	// false: the pass attaches that image and `beginPass` must enable the depth-stencil slot.
	const bool hasDepth = description.depth || description.externalDepth != 0;
	target.description_ = description;
	target.description_.depth = hasDepth;
	target.width_ = description.width;
	target.height_ = description.height;
	target.attachments_ = std::make_shared<std::vector<Kld::FramebufferAttachment>>();
	// `CreateFramebuffer` keeps this pointer, and the recorded command is processed at
	// submission time - after this function and possibly after the target itself - so the array
	// is pinned by the factory exactly like a mesh's vertex bytes.
	factory.retain(target.attachments_);

	const std::uint32_t sampled =
		description.sampleable ? std::uint32_t(Kld::IMAGE_USAGE_SAMPLED) : 0u;
	const std::uint32_t storage =
		description.storage ? std::uint32_t(Kld::IMAGE_USAGE_STORAGE) : 0u;
	const std::uint32_t colorUsage =
		std::uint32_t(Kld::IMAGE_USAGE_COLOR_ATTACHMENT) | sampled | storage;
	const auto externalColorAt = [&](std::size_t index) -> Kld::HandleId {
		return index < description.externalColors.size()
			? description.externalColors[index] : Kld::HandleId(0);
	};
	target.colors_.reserve(1u + description.extraColorFormats.size());
	if (externalColorAt(0) != 0) {
		target.colors_.emplace_back();
	} else {
		target.colors_.push_back(factory.createImage2D(
			description.colorFormat, description.width, description.height, description.mipLevels,
			colorUsage));
	}
	for (std::size_t extraIndex = 0; extraIndex < description.extraColorFormats.size(); ++extraIndex) {
		const Kld::TextureFormat format = description.extraColorFormats[extraIndex];
		if (externalColorAt(1u + extraIndex) != 0) {
			target.colors_.emplace_back();
		} else {
			target.colors_.push_back(factory.createImage2D(
				format, description.width, description.height, 1, colorUsage));
		}
	}
	if (multisampled) {
		target.multisampledColors_.reserve(target.colors_.size());
		target.multisampledColors_.push_back(factory.createMultisampledImage2D(
			description.colorFormat, description.width, description.height, samples,
			std::uint32_t(Kld::IMAGE_USAGE_COLOR_ATTACHMENT)));
		for (const Kld::TextureFormat format : description.extraColorFormats) {
			target.multisampledColors_.push_back(factory.createMultisampledImage2D(
				format, description.width, description.height, samples,
				std::uint32_t(Kld::IMAGE_USAGE_COLOR_ATTACHMENT)));
		}
	}
	for (std::size_t index = 0; index < target.colors_.size(); ++index) {
		const Kld::HandleId handle = multisampled
			? target.multisampledColors_[index].id()
			: (target.colors_[index].id() != 0 ? target.colors_[index].id() : externalColorAt(index));
		target.attachments_->push_back(Kld::FramebufferAttachment {
			handle, Kld::FramebufferAttachmentRole::Color,
			static_cast<std::uint32_t>(index)
		});
	}
	if (hasDepth) {
		Kld::HandleId depthHandle = description.externalDepth;
		if (depthHandle == 0) {
			if (multisampled) {
				target.depth_ = factory.createMultisampledImage2D(
					description.depthFormat, description.width, description.height, samples,
					std::uint32_t(Kld::IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT));
				target.resolvedDepth_ = factory.createImage2D(
					description.depthFormat, description.width, description.height, 1,
					std::uint32_t(Kld::IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT) | sampled);
				depthHandle = target.depth_.id();
			} else {
				target.depth_ = factory.createImage2D(
					description.depthFormat, description.width, description.height, 1,
					std::uint32_t(Kld::IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT) | sampled);
				depthHandle = target.depth_.id();
			}
		}
		target.attachments_->push_back(Kld::FramebufferAttachment {
			depthHandle, depthAttachmentRoleFor(description.depthFormat), 0
		});
	}
	target.attachmentCount_ = static_cast<std::uint32_t>(target.attachments_->size());
	target.framebuffer_ = factory.createFramebuffer(description.width, description.height,
													target.attachments_->data(),
													target.attachmentCount_);
	return target;
}

RenderPassScope RenderTarget::beginPass(CommandBuffer& commands,
										const RenderPassOptions& options,
										std::span<const RenderSubpassDescription> subpasses) const
{
	if (!isValid()) {
		throw std::logic_error("RenderTarget: the target is invalid");
	}
	// Both the attachment entries and the descriptor they hang off are heap objects retained by the
	// factory until submission, so the recorded command can never dangle - even if the returned
	// scope is destroyed on the same line it was created.
	auto colorAttachments = std::make_shared<std::vector<Kld::RenderPassColorAttachment>>();
	colorAttachments->reserve(colors_.size());
	for (std::size_t index = 0; index < colors_.size(); ++index) {
		Kld::RenderPassColorAttachment attachment {};
		attachment.colorAttachmentIndex = static_cast<std::uint32_t>(index);
		attachment.loadOp = options.clearColor ? Kld::AttachmentLoadOp::Clear
							   : Kld::AttachmentLoadOp::Load;
		attachment.storeOp = options.storeColor ? Kld::AttachmentStoreOp::Store
							: Kld::AttachmentStoreOp::DontCare;
		const glm::fvec4 clear = index == 0
			? description_.clearColor
			: (index - 1 < description_.extraClearColors.size()
				? description_.extraClearColors[index - 1] : glm::fvec4(0.0f));
		attachment.clearColor[0] = clear.r;
		attachment.clearColor[1] = clear.g;
		attachment.clearColor[2] = clear.b;
		attachment.clearColor[3] = clear.a;
		colorAttachments->push_back(attachment);
	}

	auto descriptor = std::make_shared<Kld::RenderPassDescriptor>();
	descriptor->framebuffer = framebuffer_.id();
	descriptor->colorAttachments = colorAttachments->data();
	descriptor->colorAttachmentCount = static_cast<std::uint32_t>(colorAttachments->size());
	const bool doClearStencil = options.clearStencil.value_or(options.clearDepth);
	const bool doStoreStencil = options.storeStencil.value_or(options.storeDepth);
	descriptor->depthStencilAttachment.enabled = description_.depth;
	descriptor->depthStencilAttachment.depthLoadOp =
		options.clearDepth ? Kld::AttachmentLoadOp::Clear : Kld::AttachmentLoadOp::Load;
	descriptor->depthStencilAttachment.depthStoreOp =
		options.storeDepth ? Kld::AttachmentStoreOp::Store : Kld::AttachmentStoreOp::DontCare;
	descriptor->depthStencilAttachment.stencilLoadOp =
		doClearStencil ? Kld::AttachmentLoadOp::Clear : Kld::AttachmentLoadOp::Load;
	descriptor->depthStencilAttachment.stencilStoreOp =
		doStoreStencil ? Kld::AttachmentStoreOp::Store : Kld::AttachmentStoreOp::DontCare;
	descriptor->depthStencilAttachment.clearDepth =
		options.clearDepthValue.value_or(description_.clearDepth);
	descriptor->depthStencilAttachment.clearStencil =
		options.clearStencilValue.value_or(description_.clearStencil);

	// Subpasses: the descriptor only borrows the list, so the entries and the colour/input-index
	// arrays they point at are retained with it until submission, like the colour attachments above.
	std::shared_ptr<std::vector<std::vector<std::uint32_t>>> subpassColorIndices;
	std::shared_ptr<std::vector<std::vector<std::uint32_t>>> subpassInputIndices;
	std::shared_ptr<std::vector<Kld::RenderPassSubpass>> subpassEntries;
	if (!subpasses.empty()) {
		subpassColorIndices = std::make_shared<std::vector<std::vector<std::uint32_t>>>();
		subpassColorIndices->reserve(subpasses.size());
		subpassInputIndices = std::make_shared<std::vector<std::vector<std::uint32_t>>>();
		subpassInputIndices->reserve(subpasses.size());
		subpassEntries = std::make_shared<std::vector<Kld::RenderPassSubpass>>();
		subpassEntries->reserve(subpasses.size());
		for (const RenderSubpassDescription& source : subpasses) {
			for (std::uint32_t index = 0; index < source.colorAttachmentCount; ++index) {
				if (source.colorAttachmentIndices[index] >= colors_.size()) {
					throw std::logic_error(
						"RenderTarget: a subpass names a colour attachment the target lacks");
				}
			}
			for (const std::uint32_t index : source.inputAttachments) {
				if (index >= colors_.size()) {
					throw std::logic_error(
						"RenderTarget: a subpass names an input attachment the target lacks");
				}
			}
			// The inner vectors do not move after this loop: the outer ones were reserved, so the
			// `data()` pointers handed to the entries below stay valid.
			if (source.colorAttachmentCount == 0) {
				subpassColorIndices->emplace_back();
			} else {
				subpassColorIndices->emplace_back(source.colorAttachmentIndices,
					source.colorAttachmentIndices + source.colorAttachmentCount);
			}
			subpassInputIndices->push_back(source.inputAttachments);
			Kld::RenderPassSubpass entry {};
			entry.colorAttachmentIndices = subpassColorIndices->back().data();
			entry.colorAttachmentCount = source.colorAttachmentCount;
			entry.usesDepthStencil = source.usesDepthStencil;
			entry.inputAttachmentIndices = subpassInputIndices->back().empty()
				? nullptr : subpassInputIndices->back().data();
			entry.inputAttachmentCount =
				static_cast<std::uint32_t>(subpassInputIndices->back().size());
			subpassEntries->push_back(entry);
		}
		descriptor->subpasses = subpassEntries->data();
		descriptor->subpassCount = static_cast<std::uint32_t>(subpassEntries->size());
	}

	if (factory_ != nullptr) {
		factory_->retain(colorAttachments);
		factory_->retain(descriptor);
		if (subpassEntries) {
			factory_->retain(subpassEntries);
			factory_->retain(subpassColorIndices);
			factory_->retain(subpassInputIndices);
		}
	}
	// A render pass owns its clip rectangle. The GUI renderer and text pass leave the GL scissor
	// test enabled with their last clip rectangle, so a target of another size (the 1024 shadow
	// maps) would otherwise clear and draw only inside that unrelated rectangle. Reset it before
	// the pass begins, so its clear is unclipped too; a pass that wants clipping sets it afterwards.
	KldOopDetail::setScissor(commands, 0, 0, description_.width, description_.height);
	KldOopDetail::beginRenderPass(commands, descriptor.get());
	return RenderPassScope(commands);
}

void RenderTarget::bindStorage(CommandBuffer& commands, std::uint32_t slot,
		Kld::StorageAccess access, std::size_t colorIndex) const
{
	if (!isValid() || colorIndex >= colors_.size()) {
		throw std::logic_error("RenderTarget: the target or colour attachment is invalid");
	}
	if (!description_.storage) {
		throw std::logic_error("RenderTarget: the target was created without storage usage");
	}
	const Kld::HandleId handle = colorImageHandle(colorIndex);
	if (handle == 0) {
		throw std::logic_error("RenderTarget: the colour attachment handle is zero");
	}
	recordBindStorageImage(commands, handle, slot, access);
}

void RenderTarget::resolve(CommandBuffer& commands) const
{
	if (!isValid() || !isMultisampled()) {
		return;
	}
	for (std::size_t index = 0;
		 index < multisampledColors_.size() && index < colors_.size(); ++index) {
		multisampledColors_[index].resolveTo(colors_[index].id(), 0, 0, 0, 0,
							 width_, height_);
	}
	if (depth_.id() != 0 && resolvedDepth_.id() != 0) {
		depth_.resolveTo(resolvedDepth_.id(), 0, 0, 0, 0, width_, height_);
	}
}

StorageTarget::StorageTarget() = default;
StorageTarget::~StorageTarget() = default;
StorageTarget::StorageTarget(StorageTarget&&) noexcept = default;
StorageTarget& StorageTarget::operator=(StorageTarget&&) noexcept = default;

StorageTarget StorageTarget::create(ResourceFactory& factory,
		const StorageTargetDescription& description)
{
	if (description.width == 0 || description.height == 0) {
		throw std::invalid_argument("StorageTarget: zero extents");
	}
	StorageTarget target;
	target.width_ = description.width;
	target.height_ = description.height;
	target.format_ = description.format;
	// Storage for the compute writer and sampled for every later reader: the two intents are
	// declared up front so no backend has to guess what the image will be bound as.
	target.image_ = factory.createImage2D(description.format, description.width,
		description.height, description.mipLevels,
		std::uint32_t(Kld::IMAGE_USAGE_STORAGE) | std::uint32_t(Kld::IMAGE_USAGE_SAMPLED));
	return target;
}

void StorageTarget::bindStorage(std::uint32_t slot, Kld::StorageAccess access) const
{
	if (!isValid()) {
		throw std::logic_error("StorageTarget: the target is invalid");
	}
	image_.bindStorage(slot, 0, 0, access);
}

StorageTextureArray::StorageTextureArray() = default;
StorageTextureArray::~StorageTextureArray() = default;
StorageTextureArray::StorageTextureArray(StorageTextureArray&&) noexcept = default;
StorageTextureArray& StorageTextureArray::operator=(StorageTextureArray&&) noexcept = default;

StorageTextureArray StorageTextureArray::create(ResourceFactory& factory,
		const StorageTextureArrayDescription& description)
{
	if (description.width == 0 || description.height == 0 || description.layers == 0) {
		throw std::invalid_argument("StorageTextureArray: zero extents or layers");
	}
	StorageTextureArray target;
	target.width_ = description.width;
	target.height_ = description.height;
	target.layers_ = description.layers;
	target.mipLevels_ = std::max<std::uint8_t>(1, description.mipLevels);
	target.format_ = description.format;
	TextureCreateOptions options;
	options.mipLevels = description.mipLevels;
	target.texture_ = factory.createTexture2DArray(description.format, description.width,
			description.height, description.layers, nullptr, options,
			std::uint32_t(Kld::IMAGE_USAGE_STORAGE) | std::uint32_t(Kld::IMAGE_USAGE_SAMPLED));
	return target;
}

void StorageTextureArray::bindStorage(std::uint32_t slot, Kld::StorageAccess access) const
{
	bindStorageMip(slot, 0, access);
}

void StorageTextureArray::bindStorageMip(std::uint32_t slot, std::uint8_t mipLevel,
					 Kld::StorageAccess access) const
{
	if (!isValid()) {
		throw std::logic_error("StorageTextureArray: the target is invalid");
	}
	if (mipLevel >= mipLevels_) {
		throw std::invalid_argument("StorageTextureArray: the mip level is outside the chain");
	}
	texture_.bindStorage(slot, mipLevel, 0, access, true);
}

void StorageTextureArray::generateMipmaps() const
{
	if (!isValid()) {
		throw std::logic_error("StorageTextureArray: the target is invalid");
	}
	texture_.generateMipmaps();
}

void StorageTextureArray::bindStorageLayer(std::uint32_t slot, std::uint16_t layer,
		Kld::StorageAccess access) const
{
	if (!isValid()) {
		throw std::logic_error("StorageTextureArray: the target is invalid");
	}
	if (layer >= layers_) {
		throw std::invalid_argument("StorageTextureArray: the layer is outside the array");
	}
	texture_.bindStorage(slot, 0, layer, access, false);
}

StorageTexture3D::StorageTexture3D() = default;
StorageTexture3D::~StorageTexture3D() = default;
StorageTexture3D::StorageTexture3D(StorageTexture3D&&) noexcept = default;
StorageTexture3D& StorageTexture3D::operator=(StorageTexture3D&&) noexcept = default;

StorageTexture3D StorageTexture3D::create(ResourceFactory& factory,
		const StorageTexture3DDescription& description)
{
	if (description.width == 0 || description.height == 0 || description.depth == 0) {
		throw std::invalid_argument("StorageTexture3D: zero extents");
	}
	StorageTexture3D target;
	target.width_ = description.width;
	target.height_ = description.height;
	target.depth_ = description.depth;
	target.format_ = description.format;
	target.texture_ = factory.createTexture3D(description.format, description.width,
			description.height, description.depth, nullptr, {},
			std::uint32_t(Kld::IMAGE_USAGE_STORAGE) | std::uint32_t(Kld::IMAGE_USAGE_SAMPLED));
	return target;
}

void StorageTexture3D::bindStorage(std::uint32_t slot, Kld::StorageAccess access) const
{
	if (!isValid()) {
		throw std::logic_error("StorageTexture3D: the target is invalid");
	}
	texture_.bindStorage(slot, 0, 0, access, false);
}

void recordImageBarrier(CommandBuffer& commands, Kld::HandleId image,
		Kld::ResourceState oldState, Kld::ResourceState newState,
		std::uint32_t sourceStages, std::uint32_t destinationStages,
		std::uint32_t sourceAccess, std::uint32_t destinationAccess)
{
	Kld::OpImageBarrier barrier {};
	barrier.image = image;
	barrier.oldState = oldState;
	barrier.newState = newState;
	barrier.sourceStages = sourceStages;
	barrier.destinationStages = destinationStages;
	barrier.sourceAccess = sourceAccess;
	barrier.destinationAccess = destinationAccess;
	commands.push({ Kld::Opcode::ImageBarrier, { .opImageBarrier = barrier } });
}

void recordBindStorageImage(CommandBuffer& commands, Kld::HandleId image,
		std::uint32_t slot, Kld::StorageAccess access)
{
	commands.push({ Kld::Opcode::BindStorageImage,
		{ .opBindStorageImage = { slot, image, 0, 0, access, false } } });
}

void recordBindStorageImage(CommandBuffer& commands, Kld::HandleId image, std::uint32_t slot,
		std::uint16_t layer, bool layered, Kld::StorageAccess access)
{
	commands.push({ Kld::Opcode::BindStorageImage,
		{ .opBindStorageImage = { slot, image, 0, layer, access, layered } } });
}

} // namespace Gfx
} // namespace Lotte
