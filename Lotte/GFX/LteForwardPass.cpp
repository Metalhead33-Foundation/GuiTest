#include <Lotte/GFX/LteForwardPass.hpp>
#include <array>
#include <memory>
#include <stdexcept>
#include <vector>

namespace Lotte {
namespace Gfx {

namespace {

/// @brief True when two frame blocks carry the same values, so a new upload is not needed.
bool sameFrame(const FrameUniforms& left, const FrameUniforms& right) noexcept
{
	return left.viewProjection == right.viewProjection &&
		   left.lightDirection == right.lightDirection &&
		   left.lightColour == right.lightColour && left.ambient == right.ambient &&
		   left.cameraPosition == right.cameraPosition;
}

/// @brief True when two surface blocks carry the same values.
bool sameSurface(const Material::SurfaceConstants& left,
				 const Material::SurfaceConstants& right) noexcept
{
	return left.baseColour == right.baseColour && left.flags == right.flags &&
		   left.surfaceParameters == right.surfaceParameters;
}

} // namespace

/**
 * @brief The heap block `CreatePipeline` keeps pointers into.
 *
 * Everything the create command points at lives here - the descriptor array, the vertex descriptor
 * and the binding layout - and the block is handed to `ResourceFactory::retain`, so it survives both
 * the move of the pass and the pass's own destruction (both are read while
 * `processCommandQueue()` runs).
 */
struct ForwardPass::Layout {
	/// @brief The pipeline's shader binaries, in stage order.
	std::vector<Kld::ShaderBinaryDescriptor> binaries;
	/// @brief Copy of the pipeline's vertex input; its span points into `ForwardPass::pipeline_`.
	Kld::VertexDescriptor vertexInput {};
	/**
	 * @brief The two uniform blocks, declared once per reading stage.
	 *
	 * Kaldi's layout entries name one stage each, and the Vulkan backend merges two entries with the
	 * same slot into one binding whose stage mask is the union - so "vertex and fragment" is spelled
	 * as two rows, not as a mask the vocabulary does not have.
	 */
	std::array<Kld::UniformBufferBindingLayout, 3> uniformBuffers { {
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(FrameUniforms)),
										  Kld::ShaderStage::Vertex },
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(FrameUniforms)),
										  Kld::ShaderStage::Fragment },
		Kld::UniformBufferBindingLayout {
			1, static_cast<std::uint32_t>(sizeof(Material::SurfaceConstants)),
			Kld::ShaderStage::Fragment },
	} };
	/**
	 * @brief The optional joint-palette storage block: one `mat4` per joint, read by the vertex
	 * stage at slot 0 of set 3.
	 *
	 * The declared range is one matrix, the smallest contract a backend can build a descriptor
	 * from; the actual bind uses the uploaded palette's full byte size.
	 */
	std::array<Kld::StorageBufferBindingLayout, 1> storageBuffers { {
		Kld::StorageBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(glm::mat4)),
										  Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Vertex },
	} };
	/// @brief The layout the pipeline is created with.
	Kld::PipelineBindingLayout binding {};
};

FrameUniforms frameUniformsOf(const Camera& camera, const Material::LightSet& lights) noexcept
{
	FrameUniforms frame;
	frame.viewProjection = camera.viewProjection();
	// The direction travels as given; the shader normalizes it, exactly like the reference does.
	frame.lightDirection = glm::fvec4(lights.directional.direction, 0.0f);
	frame.lightColour = glm::fvec4(lights.directional.colour, 0.0f);
	frame.ambient = glm::fvec4(lights.ambient, 0.0f);
	frame.cameraPosition = glm::fvec4(camera.position(), 0.0f);
	return frame;
}

ForwardPass::ForwardPass() = default;
ForwardPass::~ForwardPass() = default;
ForwardPass::ForwardPass(ForwardPass&&) noexcept = default;
ForwardPass& ForwardPass::operator=(ForwardPass&&) noexcept = default;

ForwardPass ForwardPass::create(ResourceFactory& factory, const Pipeline& pipeline, bool skinned)
{
	if (pipeline.shaderBinaries().empty()) {
		throw std::invalid_argument("ForwardPass: the pipeline has no shader binary");
	}

	ForwardPass pass;
	pass.factory_ = &factory;
	pass.pipeline_ = pipeline;
	pass.skinning_ = skinned;

	auto layout = std::make_shared<Layout>();
	layout->binaries = pass.pipeline_.shaderDescriptors();
	// A copy: `Pipeline::vertexInput()` returns a descriptor by value, and the create command keeps
	// the pointer. The span inside still points at `pass.pipeline_`, which outlives submission.
	layout->vertexInput = pass.pipeline_.vertexInput();
	layout->binding.uniformBuffers = layout->uniformBuffers.data();
	layout->binding.uniformBufferCount =
		static_cast<std::uint32_t>(layout->uniformBuffers.size());
	if (skinned) {
		// Storage buffers live in set 3; the shader declares `[[vk::binding(0, 3)]]`.
		layout->binding.storageBuffers = layout->storageBuffers.data();
		layout->binding.storageBufferCount = 1;
	}
	factory.retain(layout);

	pass.pipelineHandle_ = factory.createPipeline(
		"LotteForwardPass", layout->binaries.data(),
		static_cast<std::uint32_t>(layout->binaries.size()), &layout->vertexInput,
		&layout->binding);
	return pass;
}

void ForwardPass::uploadFrame(const FrameUniforms& frame)
{
	if (hasFrame_ && sameFrame(lastFrame_, frame)) {
		return;
	}
	frameData_ = std::make_shared<FrameUniforms>(frame);
	// `createBuffer` retains the payload for us; the second use of the shared pointer is belt and
	// braces for a caller that drops the pass before `submit()`.
	frameBuffer_ = factory_->createBuffer(static_cast<std::uint32_t>(sizeof(FrameUniforms)),
										  Kld::BUFFER_USAGE_UNIFORM, frameData_.get(), frameData_);
	lastFrame_ = frame;
	hasFrame_ = true;
}

void ForwardPass::uploadSurface(const Material::SurfaceConstants& surface)
{
	if (hasSurface_ && sameSurface(lastSurface_, surface)) {
		return;
	}
	surfaceData_ = std::make_shared<Material::SurfaceConstants>(surface);
	surfaceBuffer_ = factory_->createBuffer(
		static_cast<std::uint32_t>(sizeof(Material::SurfaceConstants)), Kld::BUFFER_USAGE_UNIFORM,
		surfaceData_.get(), surfaceData_);
	lastSurface_ = surface;
	hasSurface_ = true;
}

void ForwardPass::record(const RenderTarget& target, const FrameUniforms& frame,
						 const Material::SurfaceConstants& surface, const MeshView& mesh,
						 const MeshDrawRange& range, const RenderPassOptions& options)
{
	recordDraw(target, frame, surface, mesh, range, nullptr, options);
}

void ForwardPass::record(const RenderTarget& target, const FrameUniforms& frame,
						 const Material::SurfaceConstants& surface, const MeshView& mesh,
						 const MeshDrawRange& range, UploadedSkinPalette& palette,
						 const RenderPassOptions& options)
{
	recordDraw(target, frame, surface, mesh, range, &palette, options);
}

void ForwardPass::recordDraw(const RenderTarget& target, const FrameUniforms& frame,
							 const Material::SurfaceConstants& surface, const MeshView& mesh,
							 const MeshDrawRange& range, UploadedSkinPalette* palette,
							 const RenderPassOptions& options)
{
	if (!isValid() || factory_ == nullptr) {
		throw std::logic_error("ForwardPass: the pass is invalid");
	}
	if (palette != nullptr && !skinning_) {
		throw std::logic_error("ForwardPass: the pipeline was not created for skinning");
	}
	if (palette != nullptr && !palette->isValid()) {
		throw std::logic_error("ForwardPass: the skin palette has no storage buffer");
	}
	if (!mesh.isValid() || range.indexCount == 0) {
		// Nothing to draw: opening a pass that would clear the target is a different decision from
		// drawing zero triangles, and it belongs to the caller.
		return;
	}
	uploadFrame(frame);
	uploadSurface(surface);

	CommandBuffer& commands = factory_->commands();
	// The palette update is recorded before the pass opens, like the uniform uploads: a buffer
	// update is not a command that may appear between BeginRenderPass and EndRenderPass.
	if (palette != nullptr) {
		palette->recordUpdate(commands);
	}
	RenderPassScope pass = target.beginPass(commands, options);

	// Top-left pixels in, HAL rectangle out: the y flip is the convention object's job, never the
	// pass's (§7.2's trap list).
	const float height = static_cast<float>(target.height());
	const PixelRect viewport = factory_->conventions().halRect(
		PixelRect { 0.0f, 0.0f, static_cast<float>(target.width()), height }, height);
	KldOopDetail::setViewport(commands, viewport.x, viewport.y, viewport.width, viewport.height,
							  0.0f, 1.0f);

	commands.push({ Kld::Opcode::BindPipeline, { .opBindPipeline = { pipelineHandle_.id() } } });
	// One recorder for the mesh bindings, shared with every other draw path in this tree.
	Lotte::Gfx::recordBind(commands, mesh);
	commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { 0, frameBuffer_.id(), 0,
											   static_cast<std::uint32_t>(
												   sizeof(FrameUniforms)) } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { 1, surfaceBuffer_.id(), 0,
											   static_cast<std::uint32_t>(
												   sizeof(Material::SurfaceConstants)) } } });
	if (palette != nullptr) {
		commands.push({ Kld::Opcode::BindStorageBuffer,
						{ .opBindStorageBuffer = { 0, palette->bufferHandle(), 0,
												   palette->sizeBytes(),
												   Kld::StorageAccess::ReadOnly } } });
	}
	Lotte::Gfx::recordDraw(commands, mesh, range);
	// `pass` records `EndRenderPass` here, after the draw and before the caller's next command.
}

} // namespace Gfx
} // namespace Lotte
