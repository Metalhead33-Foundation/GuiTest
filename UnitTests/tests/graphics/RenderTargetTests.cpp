/**
 * @file RenderTargetTests.cpp
 * @brief The render target's create/pass command stream, inspected without a device.
 *
 * Like `MeshUploadTests`, these tests read the recorded `GfxOp` batch: what a render target
 * *records* is exactly the part a GPU cannot tell us, and a `CommandBuffer` needs no backend.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/LteKld.hpp>
#include <algorithm>
#include <iterator>
#include <vector>

namespace {

/// @brief Copies the dispatcher's write buffer (what the next submit would see).
std::vector<Kld::GfxOp> writeOps(Lotte::CommandBuffer& dispatcher)
{
	std::vector<Kld::GfxOp> ops;
	dispatcher.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	return ops;
}

/// @brief Finds the first recorded command with @p opcode.
const Kld::GfxOp* findOp(const std::vector<Kld::GfxOp>& ops, Kld::Opcode opcode)
{
	const auto found = std::find_if(ops.begin(), ops.end(),
									[opcode](const Kld::GfxOp& op) { return op.opcode == opcode; });
	return found == ops.end() ? nullptr : &*found;
}

/// @brief Counts the recorded commands with @p opcode.
std::size_t countOps(const std::vector<Kld::GfxOp>& ops, Kld::Opcode opcode)
{
	return static_cast<std::size_t>(
		std::count_if(ops.begin(), ops.end(),
					  [opcode](const Kld::GfxOp& op) { return op.opcode == opcode; }));
}

Lotte::Gfx::RenderTargetDescription descriptionFor(std::uint16_t width, std::uint16_t height)
{
	Lotte::Gfx::RenderTargetDescription description;
	description.width = width;
	description.height = height;
	return description;
}

} // namespace

TEST_CASE("A render target creates two images and a framebuffer", "[rendertarget][gfx]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	Lotte::Gfx::RenderTargetDescription description = descriptionFor(320, 200);
	description.colorFormat = Kld::TextureFormat::RGBA16F;

	const Lotte::Gfx::RenderTarget target = Lotte::Gfx::RenderTarget::create(factory, description);
	REQUIRE(target.isValid());
	CHECK(target.width() == 320);
	CHECK(target.height() == 200);

	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::CreateImage2D) == 2);
	CHECK(countOps(ops, Kld::Opcode::CreateFramebuffer) == 1);

	const Kld::GfxOp* framebuffer = findOp(ops, Kld::Opcode::CreateFramebuffer);
	REQUIRE(framebuffer != nullptr);
	CHECK(framebuffer->opt.opCreateFramebuffer.width == 320);
	CHECK(framebuffer->opt.opCreateFramebuffer.height == 200);
	CHECK(framebuffer->opt.opCreateFramebuffer.attachmentCount == 2);

	// The colour image is declared as both an attachment and a sample source, so a backend that
	// needs the intent up front has it.
	const Kld::GfxOp* image = findOp(ops, Kld::Opcode::CreateImage2D);
	REQUIRE(image != nullptr);
	CHECK(image->opt.opCreateImage2D.format == Kld::TextureFormat::RGBA16F);
	CHECK((image->opt.opCreateImage2D.usage & Kld::IMAGE_USAGE_COLOR_ATTACHMENT) != 0u);
	CHECK((image->opt.opCreateImage2D.usage & Kld::IMAGE_USAGE_SAMPLED) != 0u);
}

TEST_CASE("A render target can attach an externally owned depth image",
		"[rendertarget][gfx]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	Lotte::Gfx::RenderTargetDescription description = descriptionFor(64, 32);
	description.depth = false;
	description.externalDepth = 4242;
	const Lotte::Gfx::RenderTarget target = Lotte::Gfx::RenderTarget::create(factory, description);
	REQUIRE(target.isValid());
	CHECK(target.description().depth);
	CHECK(target.description().externalDepth == 4242);
	CHECK(target.depthImage().id() == 0);

	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	// Only the colour image is created; the depth attachment is the caller's.
	CHECK(countOps(ops, Kld::Opcode::CreateImage2D) == 1);
	const Kld::GfxOp* framebuffer = findOp(ops, Kld::Opcode::CreateFramebuffer);
	REQUIRE(framebuffer != nullptr);
	CHECK(framebuffer->opt.opCreateFramebuffer.attachmentCount == 2);
	CHECK(framebuffer->opt.opCreateFramebuffer.attachments[1].image == 4242);
	CHECK(framebuffer->opt.opCreateFramebuffer.attachments[1].role
		== Kld::FramebufferAttachmentRole::Depth);

	{
		Lotte::Gfx::RenderPassScope pass =
			target.beginPass(commands, Lotte::Gfx::RenderPassOptions { true, false });
	}
	const std::vector<Kld::GfxOp> passOps = writeOps(commands);
	const Kld::GfxOp* begin = findOp(passOps, Kld::Opcode::BeginRenderPass);
	REQUIRE(begin != nullptr);
	const Kld::RenderPassDescriptor* descriptor = begin->opt.opBeginRenderPass.descriptor;
	REQUIRE(descriptor != nullptr);
	CHECK(descriptor->depthStencilAttachment.enabled);
	CHECK(descriptor->depthStencilAttachment.depthLoadOp == Kld::AttachmentLoadOp::Load);
}

TEST_CASE("A render target creates a colour and normal framebuffer for MRT",
		"[rendertarget][gfx][mrt]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	Lotte::Gfx::RenderTargetDescription description = descriptionFor(64, 32);
	description.colorFormat = Kld::TextureFormat::RGBA16F;
	description.extraColorFormats = { Kld::TextureFormat::RGBA16F };
	description.extraClearColors = { glm::fvec4(0.5f, 0.5f, 1.0f, 0.0f) };
	const Lotte::Gfx::RenderTarget target = Lotte::Gfx::RenderTarget::create(factory, description);
	REQUIRE(target.isValid());
	CHECK(target.colorAttachmentCount() == 2);
	CHECK(target.colorImage(1).id() != 0);

	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::CreateImage2D) == 3);
	const Kld::GfxOp* framebuffer = findOp(ops, Kld::Opcode::CreateFramebuffer);
	REQUIRE(framebuffer != nullptr);
	CHECK(framebuffer->opt.opCreateFramebuffer.attachmentCount == 3);
	CHECK(framebuffer->opt.opCreateFramebuffer.attachments[1].role ==
		Kld::FramebufferAttachmentRole::Color);
	CHECK(framebuffer->opt.opCreateFramebuffer.attachments[1].colorAttachmentIndex == 1u);

	{
		Lotte::Gfx::RenderPassScope pass = target.beginPass(commands);
	}
	const std::vector<Kld::GfxOp> passOps = writeOps(commands);
	const Kld::GfxOp* begin = findOp(passOps, Kld::Opcode::BeginRenderPass);
	REQUIRE(begin != nullptr);
	const Kld::RenderPassDescriptor* descriptor = begin->opt.opBeginRenderPass.descriptor;
	REQUIRE(descriptor != nullptr);
	CHECK(descriptor->colorAttachmentCount == 2);
	CHECK(descriptor->colorAttachments[1].colorAttachmentIndex == 1u);
	CHECK(descriptor->colorAttachments[1].clearColor[0] == Catch::Approx(0.5f));
	CHECK(descriptor->colorAttachments[1].clearColor[2] == Catch::Approx(1.0f));
}

TEST_CASE("A pass brackets its draws and honours the clear choice", "[rendertarget][gfx]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	Lotte::Gfx::RenderTargetDescription description = descriptionFor(64, 64);
	description.depth = false;
	description.clearColor = glm::fvec4(0.25f, 0.5f, 0.75f, 1.0f);
	const Lotte::Gfx::RenderTarget target = Lotte::Gfx::RenderTarget::create(factory, description);
	REQUIRE(target.isValid());

	{
		Lotte::Gfx::RenderPassScope pass =
			target.beginPass(commands, Lotte::Gfx::RenderPassOptions { false, false });
		REQUIRE(pass.isOpen());
		// Ending early is idempotent, and the destructor then does nothing.
		pass.end();
		pass.end();
		CHECK_FALSE(pass.isOpen());
	}
	{
		Lotte::Gfx::RenderPassScope pass = target.beginPass(commands);
		CHECK(pass.isOpen());
	}

	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::BeginRenderPass) == 2);
	CHECK(countOps(ops, Kld::Opcode::EndRenderPass) == 2);

	// The first pass loads instead of clearing, and has no depth attachment.
	const auto begins = std::find_if(ops.begin(), ops.end(), [](const Kld::GfxOp& op) {
		return op.opcode == Kld::Opcode::BeginRenderPass;
	});
	REQUIRE(begins != ops.end());
	const Kld::RenderPassDescriptor* first = begins->opt.opBeginRenderPass.descriptor;
	REQUIRE(first != nullptr);
	CHECK(first->framebuffer == target.framebuffer());
	CHECK(first->colorAttachmentCount == 1);
	CHECK(first->depthStencilAttachment.enabled == false);
	REQUIRE(first->colorAttachments != nullptr);
	CHECK(first->colorAttachments[0].loadOp == Kld::AttachmentLoadOp::Load);
	CHECK(first->colorAttachments[0].storeOp == Kld::AttachmentStoreOp::Store);

	// The second pass is the default one: clear, with the description's colour.
	const auto second = std::find_if(std::next(begins), ops.end(), [](const Kld::GfxOp& op) {
		return op.opcode == Kld::Opcode::BeginRenderPass;
	});
	REQUIRE(second != ops.end());
	const Kld::RenderPassDescriptor* descriptor = second->opt.opBeginRenderPass.descriptor;
	REQUIRE(descriptor != nullptr);
	REQUIRE(descriptor->colorAttachments != nullptr);
	CHECK(descriptor->colorAttachments[0].loadOp == Kld::AttachmentLoadOp::Clear);
	CHECK(descriptor->colorAttachments[0].clearColor[0] == Catch::Approx(0.25f));
	CHECK(descriptor->colorAttachments[0].clearColor[1] == Catch::Approx(0.5f));
	CHECK(descriptor->colorAttachments[0].clearColor[2] == Catch::Approx(0.75f));
}

TEST_CASE("A pass can ask the backend to skip an attachment store", "[rendertarget][gfx]")
{
	// `storeColor` / `storeDepth` false record `AttachmentStoreOp::DontCare`: how a pass tells
	// an explicit or tile-based backend that the attachment is dead afterwards. The Vulkan
	// backend answers it by selecting a render-pass variant whose store is `DONT_CARE`; the
	// default pass keeps storing everything, which the test above pins.
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	const Lotte::Gfx::RenderTarget target =
		Lotte::Gfx::RenderTarget::create(factory, descriptionFor(64, 64));
	REQUIRE(target.isValid());

	Lotte::Gfx::RenderPassOptions options;
	options.clearColor = false;
	options.clearDepth = false;
	options.storeColor = false;
	options.storeDepth = false;
	{
		Lotte::Gfx::RenderPassScope pass = target.beginPass(commands, options);
		REQUIRE(pass.isOpen());
	}
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	const Kld::GfxOp* begin = findOp(ops, Kld::Opcode::BeginRenderPass);
	REQUIRE(begin != nullptr);
	const Kld::RenderPassDescriptor* descriptor = begin->opt.opBeginRenderPass.descriptor;
	REQUIRE(descriptor != nullptr);
	REQUIRE(descriptor->colorAttachments != nullptr);
	CHECK(descriptor->colorAttachments[0].loadOp == Kld::AttachmentLoadOp::Load);
	CHECK(descriptor->colorAttachments[0].storeOp == Kld::AttachmentStoreOp::DontCare);
	CHECK(descriptor->depthStencilAttachment.depthStoreOp == Kld::AttachmentStoreOp::DontCare);
	CHECK(descriptor->depthStencilAttachment.stencilStoreOp == Kld::AttachmentStoreOp::DontCare);
}

TEST_CASE("A pass can describe subpasses and advance through them", "[rendertarget][gfx]")
{
	// A multi-subpass pass: two colour attachments, subpass 0 writes attachment 0 and subpass 1
	// writes attachment 1, both using depth. The descriptor carries the subpass list and
	// `RenderPassScope::nextSubpass` records `NextSubpass` between the two.
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	Lotte::Gfx::RenderTargetDescription description = descriptionFor(64, 32);
	description.colorFormat = Kld::TextureFormat::RGBA16F;
	description.extraColorFormats = { Kld::TextureFormat::RGBA16F };
	const Lotte::Gfx::RenderTarget target = Lotte::Gfx::RenderTarget::create(factory, description);
	REQUIRE(target.isValid());
	REQUIRE(target.colorAttachmentCount() == 2);

	static const std::uint32_t first[] = { 0u };
	static const std::uint32_t second[] = { 1u };
	const Lotte::Gfx::RenderSubpassDescription subpasses[] {
		{ first, 1u, true },
		{ second, 1u, false },
	};
	{
		Lotte::Gfx::RenderPassScope pass = target.beginPass(commands, {}, subpasses);
		REQUIRE(pass.isOpen());
		pass.nextSubpass();
	}
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	const Kld::GfxOp* begin = findOp(ops, Kld::Opcode::BeginRenderPass);
	REQUIRE(begin != nullptr);
	const Kld::RenderPassDescriptor* descriptor = begin->opt.opBeginRenderPass.descriptor;
	REQUIRE(descriptor != nullptr);
	REQUIRE(descriptor->subpasses != nullptr);
	REQUIRE(descriptor->subpassCount == 2u);
	CHECK(descriptor->subpasses[0].colorAttachmentCount == 1u);
	CHECK(descriptor->subpasses[0].colorAttachmentIndices[0] == 0u);
	CHECK(descriptor->subpasses[0].usesDepthStencil);
	CHECK(descriptor->subpasses[1].colorAttachmentCount == 1u);
	CHECK(descriptor->subpasses[1].colorAttachmentIndices[0] == 1u);
	CHECK_FALSE(descriptor->subpasses[1].usesDepthStencil);

	// `NextSubpass` is recorded inside the bracket.
	const Kld::GfxOp* next = findOp(ops, Kld::Opcode::NextSubpass);
	REQUIRE(next != nullptr);
	const Kld::GfxOp* end = findOp(ops, Kld::Opcode::EndRenderPass);
	REQUIRE(end != nullptr);
	CHECK(begin < next);
	CHECK(next < end);

	// A subpass that names an attachment the target does not have is refused before anything is
	// recorded, rather than becoming a render pass Vulkan would reject.
	static const std::uint32_t missing[] = { 2u };
	const Lotte::Gfx::RenderSubpassDescription bad[] { { missing, 1u, true } };
	CHECK_THROWS_AS(target.beginPass(commands, {}, bad), std::logic_error);
}

TEST_CASE("A depth attachment is enabled and cleared when asked", "[rendertarget][gfx]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	Lotte::Gfx::RenderTargetDescription description = descriptionFor(32, 32);
	description.clearDepth = 0.0f;
	const Lotte::Gfx::RenderTarget target = Lotte::Gfx::RenderTarget::create(factory, description);
	REQUIRE(target.isValid());
	{
		Lotte::Gfx::RenderPassScope pass = target.beginPass(commands);
	}
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	const Kld::GfxOp* begin = findOp(ops, Kld::Opcode::BeginRenderPass);
	REQUIRE(begin != nullptr);
	const Kld::RenderPassDescriptor* descriptor = begin->opt.opBeginRenderPass.descriptor;
	REQUIRE(descriptor != nullptr);
	CHECK(descriptor->depthStencilAttachment.enabled);
	CHECK(descriptor->depthStencilAttachment.depthLoadOp == Kld::AttachmentLoadOp::Clear);
	CHECK(descriptor->depthStencilAttachment.clearDepth == Catch::Approx(0.0f));
}

TEST_CASE("A render pass resets the scissor to its own framebuffer", "[rendertarget][gfx]")
{
	// The GUI and text passes leave the GL scissor test enabled with their last clip rectangle.
	// A later target with other dimensions (a 1024 shadow map, for example) must not inherit it:
	// every pass starts with a scissor covering the whole framebuffer, recorded before the clear.
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	const Lotte::Gfx::RenderTarget target =
		Lotte::Gfx::RenderTarget::create(factory, descriptionFor(320, 200));
	REQUIRE(target.isValid());
	{
		Lotte::Gfx::RenderPassScope pass = target.beginPass(commands);
	}
	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	const auto scissor = std::find_if(ops.begin(), ops.end(), [](const Kld::GfxOp& op) {
		return op.opcode == Kld::Opcode::SetScissor;
	});
	const auto begin = std::find_if(ops.begin(), ops.end(), [](const Kld::GfxOp& op) {
		return op.opcode == Kld::Opcode::BeginRenderPass;
	});
	REQUIRE(scissor != ops.end());
	REQUIRE(begin != ops.end());
	CHECK(scissor < begin);
	CHECK(scissor->opt.opSetScissor.x == 0);
	CHECK(scissor->opt.opSetScissor.y == 0);
	CHECK(scissor->opt.opSetScissor.width == 320u);
	CHECK(scissor->opt.opSetScissor.height == 200u);
}

TEST_CASE("A render target refuses an empty description", "[rendertarget][gfx]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	CHECK_THROWS(Lotte::Gfx::RenderTarget::create(factory, descriptionFor(0, 64)));
	CHECK_THROWS(Lotte::Gfx::RenderTarget::create(factory, descriptionFor(64, 0)));

	// And a default-constructed target cannot open a pass at all.
	Lotte::Gfx::RenderTarget empty;
	CHECK_FALSE(empty.isValid());
	CHECK_THROWS(empty.beginPass(commands));
}

TEST_CASE("A multisampled render target creates MS attachments and resolves colour",
		"[rendertarget][msaa][gfx]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	Lotte::Gfx::RenderTargetDescription description = descriptionFor(64, 32);
	description.colorFormat = Kld::TextureFormat::RGBA16F;
	description.extraColorFormats.push_back(Kld::TextureFormat::RGBA16F);
	description.samples = 4;

	const Lotte::Gfx::RenderTarget target =
		Lotte::Gfx::RenderTarget::create(factory, description);
	REQUIRE(target.isValid());
	CHECK(target.samples() == 4);
	CHECK(target.isMultisampled());
	CHECK(target.colorAttachmentCount() == 2);
	CHECK(target.colorImage().id() != target.multisampledColorImage().id());
	CHECK(target.colorImage(1).id() != target.multisampledColorImage(1).id());

	const std::vector<Kld::GfxOp> createOps = writeOps(commands);
	// Two multisampled colour attachments and the multisampled depth attachment.
	CHECK(countOps(createOps, Kld::Opcode::CreateMultisampledImage2D) == 3);
	// One single-sample resolve image per colour attachment plus the depth resolve image.
	CHECK(countOps(createOps, Kld::Opcode::CreateImage2D) == 3);
	CHECK(target.depthImage().id() != target.multisampledDepthImage().id());

	const Kld::GfxOp* framebuffer = findOp(createOps, Kld::Opcode::CreateFramebuffer);
	REQUIRE(framebuffer != nullptr);
	CHECK(framebuffer->opt.opCreateFramebuffer.attachmentCount == 3);
	const auto& attachments = framebuffer->opt.opCreateFramebuffer.attachments;
	CHECK(attachments[0].image == target.multisampledColorImage(0).id());
	CHECK(attachments[1].image == target.multisampledColorImage(1).id());
	CHECK(attachments[2].image == target.multisampledDepthImage().id());

	target.resolve(commands);
	const std::vector<Kld::GfxOp> resolveOps = writeOps(commands);
	CHECK(countOps(resolveOps, Kld::Opcode::ResolveImage2D) == 3);
	const Kld::GfxOp* resolve = findOp(resolveOps, Kld::Opcode::ResolveImage2D);
	REQUIRE(resolve != nullptr);
	CHECK(resolve->opt.opResolveImage2D.source == target.multisampledColorImage(0).id());
	CHECK(resolve->opt.opResolveImage2D.destination == target.colorImage(0).id());
	CHECK(resolve->opt.opResolveImage2D.width == 64u);
	CHECK(resolve->opt.opResolveImage2D.height == 32u);
	std::vector<Kld::OpResolveImage2D> resolves;
	for (const Kld::GfxOp& op : resolveOps) {
		if (op.opcode == Kld::Opcode::ResolveImage2D) {
			resolves.push_back(op.opt.opResolveImage2D);
		}
	}
	REQUIRE(resolves.size() == 3);
	CHECK(resolves[2].source == target.multisampledDepthImage().id());
	CHECK(resolves[2].destination == target.depthImage().id());
	CHECK(resolves[2].width == 64u);
	CHECK(resolves[2].height == 32u);

	// A single-sample target needs no resolve command.
	Lotte::Gfx::RenderTargetDescription singleDescription = descriptionFor(8, 8);
	singleDescription.samples = 1;
	singleDescription.depth = false;
	const Lotte::Gfx::RenderTarget single =
		Lotte::Gfx::RenderTarget::create(factory, singleDescription);
	CHECK_FALSE(single.isMultisampled());
	const std::size_t before = writeOps(commands).size();
	single.resolve(commands);
	CHECK(writeOps(commands).size() == before);
}

TEST_CASE("A multisampled render target validates its description", "[rendertarget][msaa][gfx]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	Lotte::Gfx::RenderTargetDescription description = descriptionFor(16, 16);

	description.samples = 0;
	CHECK_THROWS(Lotte::Gfx::RenderTarget::create(factory, description));
	description.samples = 3;
	CHECK_THROWS(Lotte::Gfx::RenderTarget::create(factory, description));
	description.samples = 128;
	CHECK_THROWS(Lotte::Gfx::RenderTarget::create(factory, description));

	description.samples = 4;
	description.externalDepth = 4242;
	CHECK_THROWS(Lotte::Gfx::RenderTarget::create(factory, description));
	description.externalDepth = 0;
	description.mipLevels = 2;
	CHECK_THROWS(Lotte::Gfx::RenderTarget::create(factory, description));
}

TEST_CASE("A storage target records its image and an explicit image barrier", "[rendertarget][storage]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	CHECK_THROWS(Lotte::Gfx::StorageTarget::create(factory, Lotte::Gfx::StorageTargetDescription {}));

	Lotte::Gfx::StorageTargetDescription description;
	description.width = 16;
	description.height = 8;
	Lotte::Gfx::StorageTarget target = Lotte::Gfx::StorageTarget::create(factory, description);
	REQUIRE(target.isValid());
	CHECK(target.width() == 16);
	CHECK(target.height() == 8);
	CHECK(target.format() == Kld::TextureFormat::RGBA16F);
	CHECK(target.imageHandle() != 0);

	target.bindStorage(0, Kld::StorageAccess::WriteOnly);
	Lotte::Gfx::recordImageBarrier(commands, target.imageHandle(),
			Kld::ResourceState::ShaderWrite, Kld::ResourceState::ShaderRead,
			Kld::PIPELINE_STAGE_COMPUTE_SHADER, Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
			Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);

	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::CreateImage2D) == 1u);
	const Kld::GfxOp* create = findOp(ops, Kld::Opcode::CreateImage2D);
	REQUIRE(create != nullptr);
	CHECK((create->opt.opCreateImage2D.usage & Kld::IMAGE_USAGE_STORAGE) != 0u);
	CHECK((create->opt.opCreateImage2D.usage & Kld::IMAGE_USAGE_SAMPLED) != 0u);

	const Kld::GfxOp* bind = findOp(ops, Kld::Opcode::BindStorageImage);
	REQUIRE(bind != nullptr);
	CHECK(bind->opt.opBindStorageImage.slot == 0u);
	CHECK(bind->opt.opBindStorageImage.image == target.imageHandle());
	CHECK(bind->opt.opBindStorageImage.access == Kld::StorageAccess::WriteOnly);

	const Kld::GfxOp* barrier = findOp(ops, Kld::Opcode::ImageBarrier);
	REQUIRE(barrier != nullptr);
	CHECK(barrier->opt.opImageBarrier.image == target.imageHandle());
	CHECK(barrier->opt.opImageBarrier.oldState == Kld::ResourceState::ShaderWrite);
	CHECK(barrier->opt.opImageBarrier.newState == Kld::ResourceState::ShaderRead);
	CHECK(barrier->opt.opImageBarrier.sourceStages == Kld::PIPELINE_STAGE_COMPUTE_SHADER);
	CHECK(barrier->opt.opImageBarrier.destinationStages == Kld::PIPELINE_STAGE_FRAGMENT_SHADER);
	CHECK(barrier->opt.opImageBarrier.sourceAccess == Kld::ACCESS_SHADER_WRITE);
	CHECK(barrier->opt.opImageBarrier.destinationAccess == Kld::ACCESS_SHADER_READ);

	Lotte::Gfx::StorageTarget empty;
	CHECK_FALSE(empty.isValid());
	CHECK_THROWS(empty.bindStorage(0));
}

TEST_CASE("A storage array records its layers, its layered bind and its slice bind",
		  "[rendertarget][array]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	CHECK_THROWS(Lotte::Gfx::StorageTextureArray::create(factory,
		Lotte::Gfx::StorageTextureArrayDescription {}));
	Lotte::Gfx::StorageTextureArrayDescription emptyLayers;
	emptyLayers.width = 8;
	emptyLayers.height = 8;
	emptyLayers.layers = 0;
	CHECK_THROWS(Lotte::Gfx::StorageTextureArray::create(factory, emptyLayers));

	Lotte::Gfx::StorageTextureArrayDescription description;
	description.width = 16;
	description.height = 8;
	description.layers = 4;
	description.mipLevels = 3;
	Lotte::Gfx::StorageTextureArray array =
		Lotte::Gfx::StorageTextureArray::create(factory, description);
	REQUIRE(array.isValid());
	CHECK(array.width() == 16);
	CHECK(array.height() == 8);
	CHECK(array.layers() == 4);
	CHECK(array.format() == Kld::TextureFormat::RGBA32F);
	CHECK(array.imageHandle() != 0);

	array.bindStorage(0, Kld::StorageAccess::ReadWrite);
	array.bindStorageLayer(1, 2, Kld::StorageAccess::WriteOnly);
	CHECK_THROWS(array.bindStorageLayer(1, 4));
	array.bindStorageMip(3, 2, Kld::StorageAccess::WriteOnly);
	CHECK_THROWS(array.bindStorageMip(3, 3));
	Lotte::Gfx::recordBindStorageImage(commands, array.imageHandle(), 2, 0, true,
		Kld::StorageAccess::WriteOnly);
	Lotte::Gfx::recordImageBarrier(commands, array.imageHandle(),
		Kld::ResourceState::ShaderWrite, Kld::ResourceState::ShaderRead,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER, Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
		Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);

	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::CreateTexture2DArray) == 1u);
	const Kld::GfxOp* create = findOp(ops, Kld::Opcode::CreateTexture2DArray);
	REQUIRE(create != nullptr);
	CHECK(create->opt.opCreateTexture2DArray.layers == 4);
	CHECK(create->opt.opCreateTexture2DArray.mipLevels == 3);
	CHECK((create->opt.opCreateTexture2DArray.usage & Kld::IMAGE_USAGE_STORAGE) != 0u);
	CHECK((create->opt.opCreateTexture2DArray.usage & Kld::IMAGE_USAGE_SAMPLED) != 0u);

	std::vector<Kld::GfxOp> binds;
	for (const Kld::GfxOp& op : ops) {
		if (op.opcode == Kld::Opcode::BindStorageImage) {
			binds.push_back(op);
		}
	}
	REQUIRE(binds.size() == 4u);
	// The whole-array bind is layered; the slice bind names layer 2 and is not layered.
	CHECK(binds[0].opt.opBindStorageImage.slot == 0u);
	CHECK(binds[0].opt.opBindStorageImage.layered);
	CHECK(binds[0].opt.opBindStorageImage.access == Kld::StorageAccess::ReadWrite);
	CHECK(binds[1].opt.opBindStorageImage.slot == 1u);
	CHECK(binds[1].opt.opBindStorageImage.layered == false);
	CHECK(binds[1].opt.opBindStorageImage.layer == 2u);
	CHECK(binds[2].opt.opBindStorageImage.slot == 3u);
	CHECK(binds[2].opt.opBindStorageImage.layered);
	CHECK(binds[2].opt.opBindStorageImage.mipLevel == 2u);
	CHECK(binds[3].opt.opBindStorageImage.slot == 2u);
	CHECK(binds[3].opt.opBindStorageImage.layered);

	Lotte::Gfx::StorageTextureArray invalid;
	CHECK_FALSE(invalid.isValid());
	CHECK_THROWS(invalid.bindStorage(0));
	CHECK_THROWS(invalid.bindStorageMip(0, 0));
	CHECK_THROWS(invalid.bindStorageLayer(0, 0));
}

TEST_CASE("A storage 3D texture records its volume, usage and storage bind",
	  "[rendertarget][volume]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	CHECK_THROWS(Lotte::Gfx::StorageTexture3D::create(factory,
		Lotte::Gfx::StorageTexture3DDescription {}));
	Lotte::Gfx::StorageTexture3DDescription description;
	description.width = 16;
	description.height = 8;
	description.depth = 24;
	Lotte::Gfx::StorageTexture3D volume =
		Lotte::Gfx::StorageTexture3D::create(factory, description);
	REQUIRE(volume.isValid());
	CHECK(volume.width() == 16);
	CHECK(volume.height() == 8);
	CHECK(volume.depth() == 24);
	CHECK(volume.format() == Kld::TextureFormat::RGBA16F);
	CHECK(volume.imageHandle() != 0);
	volume.bindStorage(0, Kld::StorageAccess::WriteOnly);

	const std::vector<Kld::GfxOp> ops = writeOps(commands);
	CHECK(countOps(ops, Kld::Opcode::CreateTexture3D) == 1u);
	const Kld::GfxOp* create = findOp(ops, Kld::Opcode::CreateTexture3D);
	REQUIRE(create != nullptr);
	CHECK(create->opt.opCreateTexture3D.width == 16);
	CHECK(create->opt.opCreateTexture3D.height == 8);
	CHECK(create->opt.opCreateTexture3D.depth == 24);
	CHECK(create->opt.opCreateTexture3D.format == Kld::TextureFormat::RGBA16F);
	CHECK((create->opt.opCreateTexture3D.usage & Kld::IMAGE_USAGE_STORAGE) != 0u);
	CHECK((create->opt.opCreateTexture3D.usage & Kld::IMAGE_USAGE_SAMPLED) != 0u);
	const Kld::GfxOp* bind = findOp(ops, Kld::Opcode::BindStorageImage);
	REQUIRE(bind != nullptr);
	CHECK(bind->opt.opBindStorageImage.image == volume.imageHandle());
	CHECK(bind->opt.opBindStorageImage.mipLevel == 0u);
	CHECK(bind->opt.opBindStorageImage.access == Kld::StorageAccess::WriteOnly);
	CHECK_FALSE(bind->opt.opBindStorageImage.layered);

	Lotte::Gfx::StorageTexture3D invalid;
	CHECK_FALSE(invalid.isValid());
	CHECK_THROWS(invalid.bindStorage(0));
}

TEST_CASE("RenderTarget selects DepthStencil and Stencil roles and tracks hasStencil",
		"[rendertarget][gfx][stencil]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);

	CHECK_FALSE(Lotte::Gfx::textureFormatHasStencil(Kld::TextureFormat::DEPTH_COMPONENT24));
	CHECK(Lotte::Gfx::textureFormatHasStencil(Kld::TextureFormat::DEPTH24_STENCIL8));
	CHECK(Lotte::Gfx::textureFormatHasStencil(Kld::TextureFormat::DEPTH32F_STENCIL8));
	CHECK(Lotte::Gfx::textureFormatHasStencil(Kld::TextureFormat::STENCIL_INDEX8));
	CHECK(Lotte::Gfx::depthAttachmentRoleFor(Kld::TextureFormat::DEPTH_COMPONENT24)
		== Kld::FramebufferAttachmentRole::Depth);
	CHECK(Lotte::Gfx::depthAttachmentRoleFor(Kld::TextureFormat::DEPTH24_STENCIL8)
		== Kld::FramebufferAttachmentRole::DepthStencil);
	CHECK(Lotte::Gfx::depthAttachmentRoleFor(Kld::TextureFormat::DEPTH32F_STENCIL8)
		== Kld::FramebufferAttachmentRole::DepthStencil);
	CHECK(Lotte::Gfx::depthAttachmentRoleFor(Kld::TextureFormat::STENCIL_INDEX8)
		== Kld::FramebufferAttachmentRole::Stencil);

	const auto checkRole = [&](Kld::TextureFormat format,
			Kld::FramebufferAttachmentRole expectedRole, bool expectedStencil,
			Kld::HandleId external = 0) {
		const std::size_t before = writeOps(commands).size();
		Lotte::Gfx::RenderTargetDescription desc = descriptionFor(32, 32);
		desc.depth = external == 0;
		desc.externalDepth = external;
		desc.depthFormat = format;
		const Lotte::Gfx::RenderTarget target = Lotte::Gfx::RenderTarget::create(factory, desc);
		REQUIRE(target.isValid());
		CHECK(target.hasStencil() == expectedStencil);
		const std::vector<Kld::GfxOp> ops = writeOps(commands);
		const Kld::GfxOp* fb = nullptr;
		for (std::size_t i = before; i < ops.size(); ++i) {
			if (ops[i].opcode == Kld::Opcode::CreateFramebuffer) {
				fb = &ops[i];
				break;
			}
		}
		REQUIRE(fb != nullptr);
		REQUIRE(fb->opt.opCreateFramebuffer.attachmentCount == 2u);
		CHECK(fb->opt.opCreateFramebuffer.attachments[1].role == expectedRole);
	};

	checkRole(Kld::TextureFormat::DEPTH_COMPONENT24, Kld::FramebufferAttachmentRole::Depth, false);
	checkRole(Kld::TextureFormat::DEPTH24_STENCIL8, Kld::FramebufferAttachmentRole::DepthStencil, true);
	checkRole(Kld::TextureFormat::DEPTH32F_STENCIL8, Kld::FramebufferAttachmentRole::DepthStencil, true);
	checkRole(Kld::TextureFormat::STENCIL_INDEX8, Kld::FramebufferAttachmentRole::Stencil, true);
	checkRole(Kld::TextureFormat::DEPTH24_STENCIL8, Kld::FramebufferAttachmentRole::DepthStencil, true, 777u);
}

TEST_CASE("RenderPassOptions decouples stencil clear/store and per-pass clear values",
		"[rendertarget][gfx][stencil]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	Lotte::Gfx::RenderTargetDescription desc = descriptionFor(32, 32);
	desc.depthFormat = Kld::TextureFormat::DEPTH24_STENCIL8;
	desc.clearDepth = 0.75f;
	desc.clearStencil = 3u;
	const Lotte::Gfx::RenderTarget target = Lotte::Gfx::RenderTarget::create(factory, desc);
	REQUIRE(target.hasStencil());

	// Default unset optionals inherit clearDepth/storeDepth and target clear values.
	const std::size_t firstStart = writeOps(commands).size();
	{
		Lotte::Gfx::RenderPassOptions defaults;
		defaults.clearDepth = true;
		defaults.storeDepth = false;
		Lotte::Gfx::RenderPassScope scope = target.beginPass(commands, defaults);
		(void)scope;
	}
	const std::vector<Kld::GfxOp> firstOps = writeOps(commands);
	const Kld::RenderPassDescriptor* firstDesc = nullptr;
	for (std::size_t i = firstStart; i < firstOps.size(); ++i) {
		if (firstOps[i].opcode == Kld::Opcode::BeginRenderPass) {
			firstDesc = firstOps[i].opt.opBeginRenderPass.descriptor;
			break;
		}
	}
	REQUIRE(firstDesc != nullptr);
	CHECK(firstDesc->depthStencilAttachment.depthLoadOp == Kld::AttachmentLoadOp::Clear);
	CHECK(firstDesc->depthStencilAttachment.stencilLoadOp == Kld::AttachmentLoadOp::Clear);
	CHECK(firstDesc->depthStencilAttachment.depthStoreOp == Kld::AttachmentStoreOp::DontCare);
	CHECK(firstDesc->depthStencilAttachment.stencilStoreOp == Kld::AttachmentStoreOp::DontCare);
	CHECK(firstDesc->depthStencilAttachment.clearDepth == Catch::Approx(0.75f));
	CHECK(firstDesc->depthStencilAttachment.clearStencil == 3u);

	// Explicit overrides split depth vs. stencil load/store and clear values.
	const std::size_t secondStart = writeOps(commands).size();
	{
		Lotte::Gfx::RenderPassOptions split;
		split.clearColor = false;
		split.clearDepth = true;
		split.storeDepth = false;
		split.clearStencil = false;
		split.storeStencil = true;
		split.clearDepthValue = 0.25f;
		split.clearStencilValue = 9u;
		Lotte::Gfx::RenderPassScope scope = target.beginPass(commands, split);
		(void)scope;
	}
	const std::vector<Kld::GfxOp> secondOps = writeOps(commands);
	const Kld::RenderPassDescriptor* secondDesc = nullptr;
	for (std::size_t i = secondStart; i < secondOps.size(); ++i) {
		if (secondOps[i].opcode == Kld::Opcode::BeginRenderPass) {
			secondDesc = secondOps[i].opt.opBeginRenderPass.descriptor;
			break;
		}
	}
	REQUIRE(secondDesc != nullptr);
	CHECK(secondDesc->depthStencilAttachment.depthLoadOp == Kld::AttachmentLoadOp::Clear);
	CHECK(secondDesc->depthStencilAttachment.stencilLoadOp == Kld::AttachmentLoadOp::Load);
	CHECK(secondDesc->depthStencilAttachment.depthStoreOp == Kld::AttachmentStoreOp::DontCare);
	CHECK(secondDesc->depthStencilAttachment.stencilStoreOp == Kld::AttachmentStoreOp::Store);
	CHECK(secondDesc->depthStencilAttachment.clearDepth == Catch::Approx(0.25f));
	CHECK(secondDesc->depthStencilAttachment.clearStencil == 9u);
}

