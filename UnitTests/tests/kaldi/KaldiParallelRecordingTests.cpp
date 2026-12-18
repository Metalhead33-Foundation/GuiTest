/**
 * @file KaldiParallelRecordingTests.cpp
 * @brief A renderer-shaped parallel recording example for the Kaldi facade.
 *
 * Four worker threads own one `CommandDispatcher` each but share one `HandleStorage`, so every
 * resource they create gets a globally unique id. The workers record a small pass each (vertex and
 * uniform buffers, texture, image, framebuffer, sampler, pipeline, draw) and hand ownership to a
 * coordinator through `release()` plus a `DeferredDestroyQueue`. The coordinator merges the worker
 * streams in a chosen order, flushes the destroy commands after them, and submits the result to a
 * recording device.
 */
#include <catch2/catch_test_macros.hpp>
#include <Kaldi/KldCommandBuffer.hpp>
#include <Kaldi/KldDevice.hpp>
#include <Kaldi/KldHal.hpp>
#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <thread>
#include <utility>
#include <vector>

namespace {

struct RecordingDevice final : Kld::Device {
	const Kld::HalCapabilities& capabilities() const override { return capabilities_; }
	Kld::HalStatus processCommandQueue(std::span<const Kld::GfxOp> commands) override
	{
		submitted.assign(commands.begin(), commands.end());
		return Kld::HalOk;
	}
	std::vector<Kld::GfxOp> submitted;
private:
	Kld::HalCapabilities capabilities_ = Kld::halCapabilitiesNone();
};

constexpr int kWorkerCount = 4;
constexpr int kPassesPerWorker = 3;

/** @brief Stable pointer payloads owned by the test, not by a worker's stack. */
struct WorkerStorage {
	std::array<Kld::FramebufferAttachment, kPassesPerWorker> attachments {};
	std::array<Kld::RenderPassColorAttachment, kPassesPerWorker> colors {};
	std::array<Kld::RenderPassDescriptor, kPassesPerWorker> passes {};
};

struct WorkerOutput {
	std::vector<Kld::HandleId> createdBuffers;
	std::vector<std::pair<Kld::ResourceHandleKind, Kld::HandleId>> owned;
};

void trackHandle(auto& proxy, Kld::ResourceHandleKind kind, WorkerOutput& output,
                 Kld::DeferredDestroyQueue<>& retired)
{
	const Kld::HandleId id = proxy.release();
	output.owned.emplace_back(kind, id);
	retired.retire(kind, id);
}

void recordWorker(int workerIndex,
                  Kld::CommandDispatcher<>& dispatcher,
                  Kld::DeferredDestroyQueue<>& retired,
                  WorkerStorage& storage,
                  WorkerOutput& output,
                  const Kld::ShaderBinaryDescriptor* shaders,
                  const Kld::VertexDescriptor* vertexInput)
{
	const Kld::SamplerWrapping wrapping[3] = {
		Kld::SamplerWrapping::REPEAT,
		Kld::SamplerWrapping::REPEAT,
		Kld::SamplerWrapping::REPEAT
	};
	for (int passIndex = 0; passIndex < kPassesPerWorker; ++passIndex) {
		auto vbo = Kld::OopFacade::createBuffer(dispatcher, 12 * 4, Kld::BUFFER_USAGE_VERTEX, nullptr);
		output.createdBuffers.push_back(vbo.id());
		auto ubo = Kld::OopFacade::createBuffer(dispatcher, 64, Kld::BUFFER_USAGE_UNIFORM, nullptr);
		output.createdBuffers.push_back(ubo.id());
		auto texture = Kld::OopFacade::createTexture2D(
			dispatcher, Kld::TextureFormat::RGBA8U, 1, false, 4, 4, nullptr);
		auto image = Kld::OopFacade::createImage2D(
			dispatcher, Kld::TextureFormat::RGBA8U, 64, 64, 1,
			Kld::IMAGE_USAGE_COLOR_ATTACHMENT | Kld::IMAGE_USAGE_SAMPLED);
		storage.attachments[passIndex] = { image.id(),
			Kld::FramebufferAttachmentRole::Color, 0 };
		auto framebuffer = Kld::OopFacade::createFramebuffer(
			dispatcher, 64, 64, &storage.attachments[passIndex], 1);
		auto sampler = Kld::OopFacade::createSampler(
			dispatcher, Kld::SamplerFiltering::LINEAR, wrapping, 1.0f, 1000.0f, 0.0f, 0.0f);
		auto pipeline = Kld::OopFacade::createPipeline(
			dispatcher, "parallel-pass", shaders, 2, vertexInput, nullptr);

		Kld::RenderPassColorAttachment& color = storage.colors[passIndex];
		color = {};
		color.colorAttachmentIndex = 0;
		color.loadOp = Kld::AttachmentLoadOp::Clear;
		color.storeOp = Kld::AttachmentStoreOp::Store;
		color.clearColor[0] = 0.1f * static_cast<float>(workerIndex);
		color.clearColor[1] = 0.1f * static_cast<float>(passIndex);
		color.clearColor[2] = 0.25f;
		color.clearColor[3] = 1.0f;
		Kld::RenderPassDescriptor& renderPass = storage.passes[passIndex];
		renderPass = {};
		renderPass.framebuffer = framebuffer.id();
		renderPass.colorAttachments = &color;
		renderPass.colorAttachmentCount = 1;

		{
			auto scope = Kld::OopFacade::beginRenderPassScope(dispatcher, &renderPass);
			Kld::OopFacade::setViewport(dispatcher, 0.0f, 0.0f, 64.0f, 64.0f, 0.0f, 1.0f);
			Kld::OopFacade::setScissor(dispatcher, 0, 0, 64, 64);
			pipeline.bind();
			texture.bind(0, Kld::TextureBindingType::Texture2D);
			sampler.bind(0);
			ubo.bindUniform(0, 0, 64);
			vbo.bindVertex(0, 0, 12);
			Kld::OopFacade::drawTriangles(dispatcher, 0, 3);
		}

		trackHandle(vbo, Kld::ResourceHandleKind::Buffer, output, retired);
		trackHandle(ubo, Kld::ResourceHandleKind::Buffer, output, retired);
		trackHandle(texture, Kld::ResourceHandleKind::Texture, output, retired);
		trackHandle(image, Kld::ResourceHandleKind::Image, output, retired);
		trackHandle(framebuffer, Kld::ResourceHandleKind::Framebuffer, output, retired);
		trackHandle(sampler, Kld::ResourceHandleKind::Sampler, output, retired);
		trackHandle(pipeline, Kld::ResourceHandleKind::Pipeline, output, retired);
	}
	dispatcher.getCommandBuffer().swapBuffers();
}

Kld::HandleId destroyedId(const Kld::GfxOp& op)
{
	if (op.opcode == Kld::Opcode::DestroyImage) return op.opt.opDestroyImage.id;
	if (op.opcode == Kld::Opcode::DestroyFramebuffer) return op.opt.opDestroyFramebuffer.id;
	if (op.opcode == Kld::Opcode::DestroyPipeline) return op.opt.opDestroyPipeline.id;
	if (op.opcode == Kld::Opcode::DestroyComputePipeline) return op.opt.opDestroyComputePipeline.id;
	if (op.opcode == Kld::Opcode::DestroyFence) return op.opt.opDestroyFence.id;
	if (op.opcode == Kld::Opcode::DestroyQueryPool) return op.opt.opDestroyQueryPool.id;
	if (op.opcode == Kld::Opcode::DestroySwapchain) return op.opt.opDestroySwapchain.id;
	return op.opt.opDestroy.id;
}

} // namespace

TEST_CASE("Renderer-shaped worker passes merge in explicit order with shared handles",
          "[kaldi][facade][parallel]")
{
	Kld::HandleStorage<> sharedHandles;
	Kld::DeferredDestroyQueue<> retired;
	std::array<std::unique_ptr<Kld::CommandDispatcher<>>, kWorkerCount> workers;
	for (auto& worker : workers) {
		worker = std::make_unique<Kld::CommandDispatcher<>>(sharedHandles);
	}
	std::array<WorkerStorage, kWorkerCount> storage {};
	std::array<WorkerOutput, kWorkerCount> outputs;

	const std::uint32_t dummyShaderWord = 0;
	const Kld::ShaderBinaryDescriptor shaders[2] = {
		{ Kld::ShaderStage::Vertex, &dummyShaderWord, 1 },
		{ Kld::ShaderStage::Fragment, &dummyShaderWord, 1 }
	};
	const Kld::VertexDescriptor vertexInput {};

	std::vector<std::thread> threads;
	for (int index = 0; index < kWorkerCount; ++index) {
		threads.emplace_back([&, index] {
			recordWorker(index, *workers[index], retired, storage[index], outputs[index],
				     shaders, &vertexInput);
		});
	}
	for (std::thread& thread : threads) {
		thread.join();
	}

	// Every resource handle allocated by concurrent workers came from the one shared pool.
	std::vector<Kld::HandleId> allOwned;
	const std::size_t resourcesPerPass = 7;
	for (const WorkerOutput& output : outputs) {
		CHECK(output.createdBuffers.size()
		      == static_cast<std::size_t>(kPassesPerWorker * 2));
		CHECK(output.owned.size()
		      == static_cast<std::size_t>(kPassesPerWorker) * resourcesPerPass);
		for (const auto& [kind, id] : output.owned) {
			(void)kind;
			allOwned.push_back(id);
		}
	}
	std::sort(allOwned.begin(), allOwned.end());
	CHECK(std::adjacent_find(allOwned.begin(), allOwned.end()) == allOwned.end());
	CHECK(allOwned.front() != 0);

	Kld::CommandDispatcher<> coordinator(sharedHandles);
	const int mergeOrder[kWorkerCount] = { 2, 0, 3, 1 };
	Kld::mergeCommandBuffers(coordinator, { workers[2].get(), workers[0].get(),
						workers[3].get(), workers[1].get() });
	retired.flushInto(coordinator);
	CHECK(retired.size() == 0);

	RecordingDevice device;
	coordinator.getCommandBuffer().swapBuffers();
	const Kld::HalStatus status = coordinator.submit(device);
	REQUIRE(status.ok());

	// Per-worker create order survives in the explicit merge order.
	std::vector<Kld::HandleId> expectedBufferOrder;
	for (int orderIndex = 0; orderIndex < kWorkerCount; ++orderIndex) {
		const WorkerOutput& output = outputs[mergeOrder[orderIndex]];
		expectedBufferOrder.insert(expectedBufferOrder.end(),
					   output.createdBuffers.begin(), output.createdBuffers.end());
	}
	std::vector<Kld::HandleId> actualBufferOrder;
	for (const Kld::GfxOp& op : device.submitted) {
		if (op.opcode == Kld::Opcode::CreateBufferObject) {
			actualBufferOrder.push_back(op.opt.opCreateBufferObject.id);
		}
	}
	CHECK(actualBufferOrder == expectedBufferOrder);

	const std::size_t expectedPasses =
		static_cast<std::size_t>(kWorkerCount * kPassesPerWorker);
	const auto countOps = [&](Kld::Opcode opcode) {
		return static_cast<std::size_t>(std::count_if(device.submitted.begin(),
			device.submitted.end(), [opcode](const Kld::GfxOp& op) {
				return op.opcode == opcode;
			}));
	};
	CHECK(countOps(Kld::Opcode::BeginRenderPass) == expectedPasses);
	CHECK(countOps(Kld::Opcode::EndRenderPass) == expectedPasses);
	CHECK(countOps(Kld::Opcode::DrawTriangles) == expectedPasses);
	CHECK(countOps(Kld::Opcode::CreateBufferObject) == expectedPasses * 2);

	// Deferred destroys are appended after every worker stream and cover each owned id once.
	const auto firstDestroy = std::find_if(device.submitted.begin(), device.submitted.end(),
		[](const Kld::GfxOp& op) {
			return op.opcode == Kld::Opcode::DestroyBufferObject
				|| op.opcode == Kld::Opcode::DestroyTexture
				|| op.opcode == Kld::Opcode::DestroySampler
				|| op.opcode == Kld::Opcode::DestroyImage
				|| op.opcode == Kld::Opcode::DestroyFramebuffer
				|| op.opcode == Kld::Opcode::DestroyPipeline;
		});
	REQUIRE(firstDestroy != device.submitted.end());
	CHECK(firstDestroy == device.submitted.begin()
		      + static_cast<std::ptrdiff_t>(
			      device.submitted.size() - allOwned.size()));
	CHECK(static_cast<std::size_t>(std::distance(firstDestroy, device.submitted.end()))
	      == allOwned.size());
	std::vector<Kld::HandleId> destroyed;
	for (auto it = firstDestroy; it != device.submitted.end(); ++it) {
		destroyed.push_back(destroyedId(*it));
	}
	std::sort(destroyed.begin(), destroyed.end());
	CHECK(destroyed == allOwned);
}
