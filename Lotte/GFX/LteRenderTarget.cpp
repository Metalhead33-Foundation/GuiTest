#include <Lotte/GFX/LteRenderTarget.hpp>
#include <stdexcept>
#include <utility>

namespace Lotte {
namespace Gfx {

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
	RenderTarget target;
	target.factory_ = &factory;
	target.description_ = description;
	target.width_ = description.width;
	target.height_ = description.height;
	target.attachments_ = std::make_shared<std::array<Kld::FramebufferAttachment, 2> >();
	// `CreateFramebuffer` keeps this pointer, and the recorded command is processed at
	// submission time - after this function and possibly after the target itself - so the array
	// is pinned by the factory exactly like a mesh's vertex bytes.
	factory.retain(target.attachments_);

	const std::uint32_t sampled =
		description.sampleable ? std::uint32_t(Kld::IMAGE_USAGE_SAMPLED) : 0u;
	target.color_ = factory.createImage2D(
		description.colorFormat, description.width, description.height, description.mipLevels,
		std::uint32_t(Kld::IMAGE_USAGE_COLOR_ATTACHMENT) | sampled);
	(*target.attachments_)[0] = Kld::FramebufferAttachment {
		target.color_.id(), Kld::FramebufferAttachmentRole::Color, 0
	};
	std::uint32_t count = 1;
	if (description.depth) {
		target.depth_ = factory.createImage2D(
			description.depthFormat, description.width, description.height, 1,
			std::uint32_t(Kld::IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT) | sampled);
		(*target.attachments_)[1] = Kld::FramebufferAttachment {
			target.depth_.id(), Kld::FramebufferAttachmentRole::Depth, 0
		};
		count = 2;
	}
	target.attachmentCount_ = count;
	target.framebuffer_ = factory.createFramebuffer(description.width, description.height,
													target.attachments_->data(), count);
	return target;
}

RenderPassScope RenderTarget::beginPass(CommandBuffer& commands,
										const RenderPassOptions& options) const
{
	if (!isValid()) {
		throw std::logic_error("RenderTarget: the target is invalid");
	}
	// Both the attachment entry and the descriptor it hangs off are heap objects retained by the
	// factory until submission, so the recorded command can never dangle - even if the returned
	// scope is destroyed on the same line it was created.
	auto colorAttachment = std::make_shared<Kld::RenderPassColorAttachment>();
	colorAttachment->colorAttachmentIndex = 0;
	colorAttachment->loadOp =
		options.clearColor ? Kld::AttachmentLoadOp::Clear : Kld::AttachmentLoadOp::Load;
	colorAttachment->storeOp = Kld::AttachmentStoreOp::Store;
	colorAttachment->clearColor[0] = description_.clearColor.r;
	colorAttachment->clearColor[1] = description_.clearColor.g;
	colorAttachment->clearColor[2] = description_.clearColor.b;
	colorAttachment->clearColor[3] = description_.clearColor.a;

	auto descriptor = std::make_shared<Kld::RenderPassDescriptor>();
	descriptor->framebuffer = framebuffer_.id();
	descriptor->colorAttachments = colorAttachment.get();
	descriptor->colorAttachmentCount = 1;
	descriptor->depthStencilAttachment.enabled = description_.depth;
	descriptor->depthStencilAttachment.depthLoadOp =
		options.clearDepth ? Kld::AttachmentLoadOp::Clear : Kld::AttachmentLoadOp::Load;
	descriptor->depthStencilAttachment.depthStoreOp = Kld::AttachmentStoreOp::Store;
	descriptor->depthStencilAttachment.stencilLoadOp =
		options.clearDepth ? Kld::AttachmentLoadOp::Clear : Kld::AttachmentLoadOp::Load;
	descriptor->depthStencilAttachment.stencilStoreOp = Kld::AttachmentStoreOp::Store;
	descriptor->depthStencilAttachment.clearDepth = description_.clearDepth;
	descriptor->depthStencilAttachment.clearStencil = description_.clearStencil;

	if (factory_ != nullptr) {
		factory_->retain(colorAttachment);
		factory_->retain(descriptor);
	}
	KldOopDetail::beginRenderPass(commands, descriptor.get());
	return RenderPassScope(commands);
}

} // namespace Gfx
} // namespace Lotte
