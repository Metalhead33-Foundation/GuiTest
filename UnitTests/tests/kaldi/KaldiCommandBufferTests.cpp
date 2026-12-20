/**
 * @file KaldiCommandBufferTests.cpp
 * @brief Validates the object-oriented facade in `Kaldi/KldCommandBuffer.hpp`.
 *
 * The facade is pure client-side bookkeeping - handle pools, a double-buffered
 * command vector and RAII proxies - so it is testable without a backend: a
 * recording `Kld::Device` captures what `submit()` would hand to a real one.
 */
#include <catch2/catch_test_macros.hpp>
#include <Kaldi/KldCommandBuffer.hpp>
#include <Kaldi/KldDevice.hpp>
#include <Kaldi/KldHal.hpp>
#include <span>
#include <vector>

namespace {

/** @brief A device that remembers the last command span instead of executing it. */
class RecordingDevice final : public Kld::Device {
public:
	const Kld::HalCapabilities& capabilities() const override { return capabilities_; }

	Kld::HalStatus processCommandQueue(std::span<const Kld::GfxOp> commands) override
	{
		submitted.assign(commands.begin(), commands.end());
		return Kld::HalOk;
	}

	/** @brief Copy of the last submitted span. */
	std::vector<Kld::GfxOp> submitted;

private:
	Kld::HalCapabilities capabilities_ = Kld::halCapabilitiesNone();
};

/** @brief Copies the read buffer of @p dispatcher (what `submit()` would see). */
std::vector<Kld::GfxOp> readBufferOf(const Kld::CommandDispatcher<>& dispatcher)
{
	std::vector<Kld::GfxOp> ops;
	dispatcher.getCommandBuffer().onReadBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	return ops;
}

} // namespace

TEST_CASE("Handles are unique across every resource kind", "[kaldi][facade]")
{
	Kld::CommandDispatcher<> dispatcher;
	const Kld::HandleId buffer = dispatcher.acquireId(Kld::ResourceHandleKind::Buffer);
	const Kld::HandleId texture = dispatcher.acquireId(Kld::ResourceHandleKind::Texture);
	const Kld::HandleId sampler = dispatcher.acquireId(Kld::ResourceHandleKind::Sampler);
	const Kld::HandleId image = dispatcher.acquireId(Kld::ResourceHandleKind::Image);

	CHECK(buffer != 0);
	// The backends reject a handle that is already live under *any* kind, so the
	// pools must not be independent.
	CHECK(buffer != texture);
	CHECK(buffer != sampler);
	CHECK(buffer != image);
	CHECK(texture != sampler);
	CHECK(texture != image);
	CHECK(sampler != image);

	dispatcher.freeId(Kld::ResourceHandleKind::Texture, texture);
	CHECK(dispatcher.acquireId(Kld::ResourceHandleKind::Fence) == texture);
}

TEST_CASE("Worker dispatchers can share one handle pool", "[kaldi][facade]")
{
	Kld::HandleStorage<> shared;
	Kld::CommandDispatcher<> first(shared);
	Kld::CommandDispatcher<> second(shared);
	const Kld::HandleId buffer = first.acquireId(Kld::ResourceHandleKind::Buffer);
	const Kld::HandleId texture = second.acquireId(Kld::ResourceHandleKind::Texture);
	CHECK(buffer != 0);
	CHECK(texture != 0);
	CHECK(buffer != texture);

	// A proxy created on either worker takes its id from the shared pool, and destroying it
	// returns that id to the same pool; the next acquisition from the other dispatcher reuses it.
	Kld::HandleId proxyId = 0;
	{
		auto proxy = Kld::OopFacade::createBuffer(second, 16);
		proxyId = proxy.id();
		CHECK(proxyId != 0);
		CHECK(proxyId != buffer);
		CHECK(proxyId != texture);
	}
	CHECK(first.acquireId(Kld::ResourceHandleKind::Image) == proxyId);
}

TEST_CASE("The dispatcher records into the write buffer only", "[kaldi][facade]")
{
	Kld::CommandDispatcher<> dispatcher;
	Kld::OopFacade::setViewport(dispatcher, 0.0f, 0.0f, 64.0f, 64.0f, 0.0f, 1.0f);
	CHECK(readBufferOf(dispatcher).empty());

	dispatcher.getCommandBuffer().swapBuffers();
	const std::vector<Kld::GfxOp> ops = readBufferOf(dispatcher);
	REQUIRE(ops.size() == 1);
	CHECK(ops[0].opcode == Kld::Opcode::SetViewport);
	CHECK(ops[0].opt.opSetViewport.width == 64.0f);
}

TEST_CASE("Proxies record their create and their destroy command", "[kaldi][facade]")
{
	Kld::CommandDispatcher<> dispatcher;
	Kld::HandleId id = 0;
	{
		auto buffer = Kld::OopFacade::createBuffer(dispatcher, 64);
		id = buffer.id();
		CHECK(id != 0);
		// The create command names the handle the proxy wraps.
		dispatcher.getCommandBuffer().swapBuffers();
		const std::vector<Kld::GfxOp> created = readBufferOf(dispatcher);
		REQUIRE(created.size() == 1);
		CHECK(created[0].opcode == Kld::Opcode::CreateBufferObject);
		CHECK(created[0].opt.opCreateBufferObject.id == id);
		CHECK(created[0].opt.opCreateBufferObject.size == 64);
	}
	dispatcher.getCommandBuffer().swapBuffers();
	const std::vector<Kld::GfxOp> ops = readBufferOf(dispatcher);
	REQUIRE(ops.size() == 1);
	CHECK(ops[0].opcode == Kld::Opcode::DestroyBufferObject);
	CHECK(ops[0].opt.opDestroy.id == id);
	// The id went back to the pool, so the next acquisition reuses it.
	CHECK(dispatcher.acquireId(Kld::ResourceHandleKind::Image) == id);
}

TEST_CASE("Moving a proxy transfers the destroy command", "[kaldi][facade]")
{
	Kld::CommandDispatcher<> dispatcher;
	Kld::HandleId id = 0;
	{
		auto source = Kld::OopFacade::createSampler(
			dispatcher, Kld::SamplerFiltering::LINEAR,
			{ Kld::SamplerWrapping::REPEAT, Kld::SamplerWrapping::REPEAT,
			  Kld::SamplerWrapping::REPEAT },
			1.0f, 1000.0f, 0.0f, 0.0f);
		id = source.id();
		auto moved = std::move(source);
		CHECK(source.id() == 0);
		CHECK(moved.id() == id);
		// Only the destination is alive, so only one destroy command appears.
		dispatcher.getCommandBuffer().swapBuffers();
		readBufferOf(dispatcher);
	}
	dispatcher.getCommandBuffer().swapBuffers();
	const std::vector<Kld::GfxOp> ops = readBufferOf(dispatcher);
	REQUIRE(ops.size() == 1);
	CHECK(ops[0].opcode == Kld::Opcode::DestroySampler);
	CHECK(ops[0].opt.opDestroy.id == id);
}

TEST_CASE("mergeCommandBuffers appends sources in order", "[kaldi][facade]")
{
	Kld::CommandDispatcher<> destination;
	Kld::CommandDispatcher<> first;
	Kld::CommandDispatcher<> second;
	Kld::OopFacade::setViewport(first, 1.0f, 1.0f, 8.0f, 8.0f, 0.0f, 1.0f);
	Kld::OopFacade::setScissor(second, 0, 0, 4, 4);
	first.getCommandBuffer().swapBuffers();
	second.getCommandBuffer().swapBuffers();

	Kld::mergeCommandBuffers(destination, first);
	Kld::mergeCommandBuffers(destination, { &second });
	destination.getCommandBuffer().swapBuffers();

	const std::vector<Kld::GfxOp> ops = readBufferOf(destination);
	REQUIRE(ops.size() == 2);
	CHECK(ops[0].opcode == Kld::Opcode::SetViewport);
	CHECK(ops[1].opcode == Kld::Opcode::SetScissor);
}

TEST_CASE("DeferredDestroyQueue records the destroy command of its kind", "[kaldi][facade]")
{
	Kld::CommandDispatcher<> dispatcher;
	const Kld::HandleId texture = dispatcher.acquireId(Kld::ResourceHandleKind::Texture);
	const Kld::HandleId image = dispatcher.acquireId(Kld::ResourceHandleKind::Image);
	Kld::DeferredDestroyQueue deferred;
	deferred.retire(Kld::ResourceHandleKind::Texture, texture);
	deferred.retire(Kld::ResourceHandleKind::Image, image);
	CHECK(deferred.size() == 2);
	deferred.flushInto(dispatcher);
	CHECK(deferred.size() == 0);

	dispatcher.getCommandBuffer().swapBuffers();
	const std::vector<Kld::GfxOp> ops = readBufferOf(dispatcher);
	REQUIRE(ops.size() == 2);
	CHECK(ops[0].opcode == Kld::Opcode::DestroyTexture);
	CHECK(ops[0].opt.opDestroy.id == texture);
	CHECK(ops[1].opcode == Kld::Opcode::DestroyImage);
	CHECK(ops[1].opt.opDestroyImage.id == image);
}

TEST_CASE("submit hands the read buffer to the device", "[kaldi][facade]")
{
	RecordingDevice device;
	Kld::CommandDispatcher<> dispatcher;
	auto target = Kld::OopFacade::createImage2D(dispatcher, Kld::TextureFormat::RGBA8U, 32, 32, 1,
						    Kld::IMAGE_USAGE_COLOR_ATTACHMENT);
	target.read2D(0, 0, 0, 0, 32, 32, nullptr, nullptr);

	dispatcher.getCommandBuffer().swapBuffers();
	const Kld::HalStatus status = dispatcher.submit(device);
	CHECK(status.ok());
	REQUIRE(device.submitted.size() == 2);
	CHECK(device.submitted[0].opcode == Kld::Opcode::CreateImage2D);
	CHECK(device.submitted[0].opt.opCreateImage2D.id == target.id());
	CHECK(device.submitted[1].opcode == Kld::Opcode::ReadImage2D);
	CHECK(device.submitted[1].opt.opReadImage2D.image == target.id());
}


TEST_CASE("The swapchain proxy records its commands and its destroy", "[kaldi][facade]")
{
	Kld::CommandDispatcher<> dispatcher;
	Kld::SwapchainDescriptor descriptor {};
	{
		Kld::OopFacade::Swapchain swapchain =
			Kld::OopFacade::createSwapchain(dispatcher, &descriptor);
		REQUIRE(swapchain.id() != 0);
		swapchain.resize(320, 200);
		swapchain.present(1);
	}
	dispatcher.getCommandBuffer().swapBuffers();
	const std::vector<Kld::GfxOp> ops = readBufferOf(dispatcher);
	REQUIRE(ops.size() == 4);
	CHECK(ops[0].opcode == Kld::Opcode::CreateSwapchain);
	CHECK(ops[1].opcode == Kld::Opcode::ResizeSwapchain);
	CHECK(ops[1].opt.opResizeSwapchain.width == 320);
	CHECK(ops[2].opcode == Kld::Opcode::PresentSwapchain);
	CHECK(ops[2].opt.opPresentSwapchain.imageIndex == 1);
	CHECK(ops[3].opcode == Kld::Opcode::DestroySwapchain);
}

TEST_CASE("Render-pass metadata preserves load and store intent", "[kaldi][facade]")
{
	Kld::CommandDispatcher<> dispatcher;
	Kld::RenderPassColorAttachment colors[2] {};
	colors[0].colorAttachmentIndex = 0;
	colors[0].loadOp = Kld::AttachmentLoadOp::Clear;
	colors[0].storeOp = Kld::AttachmentStoreOp::Store;
	colors[0].clearColor[0] = 0.25f;
	colors[0].clearColor[1] = 0.5f;
	colors[0].clearColor[2] = 0.75f;
	colors[0].clearColor[3] = 1.0f;
	colors[1].colorAttachmentIndex = 1;
	colors[1].loadOp = Kld::AttachmentLoadOp::DontCare;
	colors[1].storeOp = Kld::AttachmentStoreOp::DontCare;

	Kld::RenderPassDescriptor descriptor {};
	descriptor.framebuffer = 42;
	descriptor.colorAttachments = colors;
	descriptor.colorAttachmentCount = 2;
	descriptor.depthStencilAttachment.enabled = true;
	descriptor.depthStencilAttachment.depthLoadOp = Kld::AttachmentLoadOp::Load;
	descriptor.depthStencilAttachment.depthStoreOp = Kld::AttachmentStoreOp::DontCare;
	descriptor.depthStencilAttachment.stencilLoadOp = Kld::AttachmentLoadOp::DontCare;
	descriptor.depthStencilAttachment.stencilStoreOp = Kld::AttachmentStoreOp::Store;
	descriptor.depthStencilAttachment.clearDepth = 0.5f;
	descriptor.depthStencilAttachment.clearStencil = 7;

	{
		auto pass = Kld::OopFacade::beginRenderPassScope(dispatcher, &descriptor);
		CHECK(pass.isOpen());
	}
	dispatcher.getCommandBuffer().swapBuffers();
	const std::vector<Kld::GfxOp> ops = readBufferOf(dispatcher);
	REQUIRE(ops.size() == 2);
	REQUIRE(ops[0].opcode == Kld::Opcode::BeginRenderPass);
	const Kld::RenderPassDescriptor* recorded = ops[0].opt.opBeginRenderPass.descriptor;
	REQUIRE(recorded == &descriptor);
	CHECK(recorded->framebuffer == 42);
	REQUIRE(recorded->colorAttachmentCount == 2);
	CHECK(recorded->colorAttachments[0].loadOp == Kld::AttachmentLoadOp::Clear);
	CHECK(recorded->colorAttachments[0].storeOp == Kld::AttachmentStoreOp::Store);
	CHECK(recorded->colorAttachments[1].loadOp == Kld::AttachmentLoadOp::DontCare);
	CHECK(recorded->colorAttachments[1].storeOp == Kld::AttachmentStoreOp::DontCare);
	CHECK(recorded->depthStencilAttachment.enabled);
	CHECK(recorded->depthStencilAttachment.depthLoadOp == Kld::AttachmentLoadOp::Load);
	CHECK(recorded->depthStencilAttachment.depthStoreOp == Kld::AttachmentStoreOp::DontCare);
	CHECK(recorded->depthStencilAttachment.stencilLoadOp == Kld::AttachmentLoadOp::DontCare);
	CHECK(recorded->depthStencilAttachment.stencilStoreOp == Kld::AttachmentStoreOp::Store);
	CHECK(recorded->depthStencilAttachment.clearDepth == 0.5f);
	CHECK(recorded->depthStencilAttachment.clearStencil == 7u);
	CHECK(ops[1].opcode == Kld::Opcode::EndRenderPass);
}

TEST_CASE("The render-pass scope brackets exactly once", "[kaldi][facade]")
{
	Kld::CommandDispatcher<> dispatcher;
	Kld::RenderPassDescriptor descriptor {};
	{
		Kld::OopFacade::RenderPass pass =
			Kld::OopFacade::beginRenderPassScope(dispatcher, &descriptor);
		CHECK(pass.isOpen());
		pass.end();
		CHECK_FALSE(pass.isOpen());
		pass.end(); // idempotent
	}
	dispatcher.getCommandBuffer().swapBuffers();
	const std::vector<Kld::GfxOp> ops = readBufferOf(dispatcher);
	REQUIRE(ops.size() == 2);
	CHECK(ops[0].opcode == Kld::Opcode::BeginRenderPass);
	CHECK(ops[1].opcode == Kld::Opcode::EndRenderPass);
}

TEST_CASE("Array textures record their usage and their layer-aware storage bindings",
		  "[kaldi][facade][array]")
{
	Kld::CommandDispatcher<> dispatcher;
	const std::uint32_t usage = Kld::IMAGE_USAGE_SAMPLED | Kld::IMAGE_USAGE_STORAGE;
	auto texture = Kld::OopFacade::createTexture2DArray(dispatcher, Kld::TextureFormat::RGBA32F, 1,
		false, 16, 16, 4, nullptr, usage);
	const Kld::HandleId id = texture.id();
	dispatcher.getCommandBuffer().swapBuffers();
	std::vector<Kld::GfxOp> ops = readBufferOf(dispatcher);
	REQUIRE(ops.size() == 1);
	CHECK(ops[0].opcode == Kld::Opcode::CreateTexture2DArray);
	CHECK(ops[0].opt.opCreateTexture2DArray.id == id);
	CHECK(ops[0].opt.opCreateTexture2DArray.width == 16);
	CHECK(ops[0].opt.opCreateTexture2DArray.height == 16);
	CHECK(ops[0].opt.opCreateTexture2DArray.layers == 4);
	CHECK(ops[0].opt.opCreateTexture2DArray.usage == usage);

	const float pixels[4] { 1.0f, 2.0f, 3.0f, 4.0f };
	texture.update2DArray(Kld::TextureFormat::RGBA32F, 0, 2, 0, 0, 1, 1, pixels);
	texture.bindStorage(0, 0, 0, Kld::StorageAccess::ReadWrite, true);
	texture.bindStorage(1, 0, 3, Kld::StorageAccess::WriteOnly, false);
	texture.bind(0, Kld::TextureBindingType::ArrayTexture2D);
	dispatcher.getCommandBuffer().swapBuffers();
	ops = readBufferOf(dispatcher);
	REQUIRE(ops.size() == 4);
	CHECK(ops[0].opcode == Kld::Opcode::UpdateTexture2DArray);
	CHECK(ops[0].opt.opUpdateTexture2DArray.layer == 2);
	CHECK(ops[0].opt.opUpdateTexture2DArray.pixels == pixels);
	CHECK(ops[1].opcode == Kld::Opcode::BindStorageImage);
	CHECK(ops[1].opt.opBindStorageImage.image == id);
	CHECK(ops[1].opt.opBindStorageImage.layered);
	CHECK(ops[1].opt.opBindStorageImage.layer == 0u);
	CHECK(ops[2].opcode == Kld::Opcode::BindStorageImage);
	CHECK(ops[2].opt.opBindStorageImage.layered == false);
	CHECK(ops[2].opt.opBindStorageImage.layer == 3u);
	CHECK(ops[3].opcode == Kld::Opcode::BindTexture);
	CHECK(ops[3].opt.opBindTexture.type == Kld::TextureBindingType::ArrayTexture2D);
}
