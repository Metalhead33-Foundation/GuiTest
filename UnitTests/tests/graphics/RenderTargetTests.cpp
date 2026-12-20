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
