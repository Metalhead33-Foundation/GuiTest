#include <Lotte/GFX/LteShellPass.hpp>
#include <algorithm>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <vector>

namespace Lotte {
namespace Gfx {
namespace {

/// @brief Heap layout block: the create op keeps pointers into it until submission.
struct ShellLayout {
	std::array<Kld::ShaderBinaryDescriptor, 2> binaries {};
	std::vector<Kld::AttributeDescriptor> attributes;
	Kld::VertexDescriptor vertexInput {};
	std::array<Kld::UniformBufferBindingLayout, 5> uniformBuffers { {
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(FrameUniforms)),
			Kld::ShaderStage::Vertex },
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(FrameUniforms)),
			Kld::ShaderStage::Fragment },
		Kld::UniformBufferBindingLayout { 1, 64u, Kld::ShaderStage::Vertex },
		Kld::UniformBufferBindingLayout { 1, 64u, Kld::ShaderStage::Fragment },
		Kld::UniformBufferBindingLayout { 2,
			static_cast<std::uint32_t>(sizeof(Material::SurfaceConstants)),
			Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::SampledTextureBindingLayout, 1> sampledTextures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Fragment },
	} };
	Kld::PipelineBindingLayout binding {};
};

/// @brief Heap layout block of the depth-only shadow pipeline (`shell_shadow.vert`/`.frag`).
///
/// Uniform 0 is the frame block (the fragment stage's alpha-test parameters), uniform 1 the shell
/// block (the vertex extrapolation and the fragment coverage cut) and uniform 3 the cascade's
/// light camera; there are no sampled textures or samplers (the cut is procedural).
struct ShellShadowLayout {
	std::array<Kld::ShaderBinaryDescriptor, 2> binaries {};
	std::vector<Kld::AttributeDescriptor> attributes;
	Kld::VertexDescriptor vertexInput {};
	std::array<Kld::UniformBufferBindingLayout, 4> uniformBuffers { {
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(FrameUniforms)),
			Kld::ShaderStage::Fragment },
		Kld::UniformBufferBindingLayout { 1, 64u, Kld::ShaderStage::Vertex },
		Kld::UniformBufferBindingLayout { 1, 64u, Kld::ShaderStage::Fragment },
		Kld::UniformBufferBindingLayout { 3, static_cast<std::uint32_t>(sizeof(glm::mat4)),
			Kld::ShaderStage::Vertex },
	} };
	Kld::PipelineBindingLayout binding {};
};

} // namespace

/// @brief `shell_common.hlsl`'s ShellConstants, member for member (64 bytes).
struct ShellPass::ShellUniforms {
	glm::fvec4 shellShape { 0.05f, 1.0f, 1.0f, 0.0f };    ///< thickness, heightAttenuation, curvature, displacement
	glm::fvec4 shellStrand { 0.5f, 0.2f, 1.0f, 0.5f };    ///< density, noiseMin, noiseMax, strandThickness
	glm::fvec4 shellAo { 2.0f, 0.0f, 8.0f, 0.0f };        ///< aoAttenuation, aoBias, layerCount, bentNormalStrength
	glm::fvec4 shellDirection { 0.0f, 0.0f, 0.0f, 0.0f }; ///< curvature displacement direction (world), w reserved
};

ShellPass::ShellPass() = default;
ShellPass::~ShellPass() = default;
ShellPass::ShellPass(ShellPass&&) noexcept = default;
ShellPass& ShellPass::operator=(ShellPass&&) noexcept = default;

ShellPass ShellPass::create(ResourceFactory& factory, std::uint32_t maxLayers)
{
	if (maxLayers == 0) {
		throw std::invalid_argument("ShellPass: maxLayers must be non-zero");
	}
	static_assert(sizeof(ShellUniforms) == 64,
		"the shell block must stay one 64-byte uniform block");
	static_assert(sizeof(Material::SurfaceConstants) == 64,
		"the material block must stay one 64-byte uniform block");
	ShellPass pass;
	pass.factory_ = &factory;
	pass.maxLayers_ = maxLayers;

	auto layout = std::make_shared<ShellLayout>();
	const EmbeddedShader& vertex = embeddedShader("shell.vert");
	const EmbeddedShader& fragment = embeddedShader("shell.frag");
	layout->binaries[0] = vertex.descriptor();
	layout->binaries[1] = fragment.descriptor();

	// Per-vertex stream: the three channels the shell shader reads, at locations 0..2. Per-instance
	// stream: the shell index, location 3 (`TEXCOORD3`), one float per layer, stage rate 1.
	const VertexLayout vertexLayout = VertexLayoutBuilder {}
										  .with(VertexChannel::Position)
										  .with(VertexChannel::Normal)
										  .with(VertexChannel::TexCoord0)
										  .withInstance(VertexChannel::TexCoord3, Kld::F32x1)
										  .build();
	layout->attributes.assign(vertexLayout.attributes().begin(),
							  vertexLayout.attributes().end());
	layout->vertexInput.stride = vertexLayout.stride();
	layout->vertexInput.descriptors = layout->attributes;
	layout->vertexInput.instanceStride = vertexLayout.instanceStride();
	layout->binding.uniformBuffers = layout->uniformBuffers.data();
	layout->binding.uniformBufferCount =
		static_cast<std::uint32_t>(layout->uniformBuffers.size());
	layout->binding.sampledTextures = layout->sampledTextures.data();
	layout->binding.sampledTextureCount =
		static_cast<std::uint32_t>(layout->sampledTextures.size());
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = static_cast<std::uint32_t>(layout->samplers.size());
	factory.retain(layout);
	pass.pipeline_ = factory.createPipeline("LotteShell", layout->binaries.data(),
											static_cast<std::uint32_t>(layout->binaries.size()),
											&layout->vertexInput, &layout->binding);

	auto shadowLayout = std::make_shared<ShellShadowLayout>();
	shadowLayout->binaries[0] = embeddedShader("shell_shadow.vert").descriptor();
	shadowLayout->binaries[1] = embeddedShader("shell_shadow.frag").descriptor();
	shadowLayout->attributes.assign(layout->attributes.begin(), layout->attributes.end());
	shadowLayout->vertexInput.stride = layout->vertexInput.stride;
	shadowLayout->vertexInput.descriptors = shadowLayout->attributes;
	shadowLayout->vertexInput.instanceStride = layout->vertexInput.instanceStride;
	shadowLayout->binding.uniformBuffers = shadowLayout->uniformBuffers.data();
	shadowLayout->binding.uniformBufferCount =
		static_cast<std::uint32_t>(shadowLayout->uniformBuffers.size());
	factory.retain(shadowLayout);
	pass.shadowPipeline_ = factory.createPipeline("LotteShellShadow",
			shadowLayout->binaries.data(),
			static_cast<std::uint32_t>(shadowLayout->binaries.size()),
			&shadowLayout->vertexInput, &shadowLayout->binding);

	pass.frameData_ = std::make_shared<FrameUniforms>();
	pass.shadowProjection_ = std::make_shared<glm::mat4>(1.0f);
	pass.shadowProjectionBuffer_ = factory.createBuffer(
		static_cast<std::uint32_t>(sizeof(glm::mat4)), Kld::BUFFER_USAGE_UNIFORM,
		pass.shadowProjection_.get(), pass.shadowProjection_);
	pass.frameBuffer_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(FrameUniforms)),
											 Kld::BUFFER_USAGE_UNIFORM, pass.frameData_.get(),
											 pass.frameData_);
	pass.shellData_ = std::make_shared<ShellUniforms>();
	pass.shellBuffer_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(ShellUniforms)),
											 Kld::BUFFER_USAGE_UNIFORM, pass.shellData_.get(),
											 pass.shellData_);
	pass.surfaceData_ = std::make_shared<Material::SurfaceConstants>();
	pass.surfaceBuffer_ = factory.createBuffer(
		static_cast<std::uint32_t>(sizeof(Material::SurfaceConstants)), Kld::BUFFER_USAGE_UNIFORM,
		pass.surfaceData_.get(), pass.surfaceData_);

	auto layers = std::make_shared<std::vector<float>>(maxLayers);
	for (std::uint32_t layer = 0; layer < maxLayers; ++layer) {
		(*layers)[layer] = float(layer);
	}
	pass.instanceStream_ = factory.createBuffer(
		maxLayers * static_cast<std::uint32_t>(sizeof(float)), Kld::BUFFER_USAGE_VERTEX,
		layers->data(), layers);
	pass.sampler_ =
		factory.createSampler(Kld::SamplerFiltering::LINEAR, Kld::SamplerWrapping::REPEAT);
	return pass;
}

bool ShellPass::isValid() const noexcept
{
	return factory_ != nullptr && pipeline_.id() != 0 && shadowPipeline_.id() != 0
		&& instanceStream_.id() != 0;
}

void ShellPass::record(const RenderTarget& target, const FrameUniforms& frame,
					   const Material::SurfaceConstants& surface, const MeshView& mesh,
					   const MeshDrawRange& range, const Material::ShellSettings& settings,
					   const ShellDrawOptions& options)
{
	if (!isValid()) {
		throw std::logic_error("ShellPass: the pass is invalid");
	}
	if (!target.isValid()) {
		throw std::logic_error("ShellPass: the target is invalid");
	}
	if (!mesh.isValid() || range.indexCount == 0) {
		return;
	}
	const std::uint32_t layers = std::min(
		Material::shellLayerCountForDistance(options.viewDistance, settings), maxLayers_);
	if (layers == 0) {
		return;
	}

	*frameData_ = frame;
	frameBuffer_.update(0, static_cast<std::uint32_t>(sizeof(FrameUniforms)), frameData_.get());
	shellData_->shellShape = glm::fvec4(settings.thickness, settings.heightAttenuation,
										settings.curvature, settings.displacementStrength);
	shellData_->shellStrand = glm::fvec4(settings.density, settings.noiseMin, settings.noiseMax,
										 settings.strandThickness);
	shellData_->shellAo = glm::fvec4(settings.aoAttenuation, settings.aoBias, float(layers),
			settings.bentNormalStrength);
	shellData_->shellDirection = glm::fvec4(options.displacementDirection, 0.0f);
	shellBuffer_.update(0, static_cast<std::uint32_t>(sizeof(ShellUniforms)), shellData_.get());
	*surfaceData_ = surface;
	surfaceBuffer_.update(0, static_cast<std::uint32_t>(sizeof(Material::SurfaceConstants)),
						  surfaceData_.get());

	Kld::HandleId baseColour = options.baseColourTexture;
	if (baseColour == 0) {
		if (!whiteFallback_) {
			whiteFallback_.emplace(
				factory_->createTexture2D(Kld::TextureFormat::RGBA8U, 1, 1, whitePixels_.data()));
		}
		baseColour = whiteFallback_->id();
	}

	CommandBuffer& commands = factory_->commands();
	RenderPassScope pass = target.beginPass(commands, options.pass);
	// Top-left pixels in, HAL rectangle out: the y flip is the convention object's job.
	const float height = static_cast<float>(target.height());
	const PixelRect viewport = factory_->conventions().halRect(
		PixelRect { 0.0f, 0.0f, static_cast<float>(target.width()), height }, height);
	KldOopDetail::setViewport(commands, viewport.x, viewport.y, viewport.width, viewport.height,
							  0.0f, 1.0f);

	// The back faces of the extruded shells are visible, so the state is Cull Off; depth test and
	// write stay on and blending is off (the shells are alpha-tested, not blended).
	Material::RenderState state;
	state.cull = Kld::CullMode::NoCulling;
	stateCache_.reset();
	stateCache_.record(commands, state,
					   factory_->conventions().frontFace(Kld::FrontFace::CounterClockwise));

	commands.push({ Kld::Opcode::BindPipeline, { .opBindPipeline = { pipeline_.id() } } });
	Gfx::recordBind(commands, mesh);
	// One per-instance stream at binding 1; divisor 1 steps one shell index per instance.
	recordBindVertexStream(commands, instanceStream_.id(),
						   static_cast<std::uint32_t>(sizeof(float)), 1u, 1u);
	commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { 0, frameBuffer_.id(), 0,
											   static_cast<std::uint32_t>(sizeof(FrameUniforms)) } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { 1, shellBuffer_.id(), 0,
											   static_cast<std::uint32_t>(sizeof(ShellUniforms)) } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { 2, surfaceBuffer_.id(), 0,
											   static_cast<std::uint32_t>(
												   sizeof(Material::SurfaceConstants)) } } });
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 0, baseColour, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	MeshDrawRange draw = range;
	draw.instanceCount = layers;
	Gfx::recordDrawInstanced(commands, mesh, draw, 0u);
}

void ShellPass::recordShadow(const RenderTarget& shadowTarget, const glm::mat4& lightViewProjection,
						const FrameUniforms& frame, const MeshView& mesh, const MeshDrawRange& range,
						const Material::ShellSettings& settings, const ShellDrawOptions& options)
{
	if (!isValid()) {
		throw std::logic_error("ShellPass: the pass is invalid");
	}
	if (!shadowTarget.isValid()) {
		throw std::logic_error("ShellPass: the shadow target is invalid");
	}
	if (!mesh.isValid() || range.indexCount == 0) {
		return;
	}
	const std::uint32_t layers = std::min(
		Material::shellLayerCountForDistance(options.viewDistance, settings), maxLayers_);
	if (layers == 0) {
		return;
	}

	*frameData_ = frame;
	frameBuffer_.update(0, static_cast<std::uint32_t>(sizeof(FrameUniforms)), frameData_.get());
	shellData_->shellShape = glm::fvec4(settings.thickness, settings.heightAttenuation,
										settings.curvature, settings.displacementStrength);
	shellData_->shellStrand = glm::fvec4(settings.density, settings.noiseMin, settings.noiseMax,
										 settings.strandThickness);
	shellData_->shellAo = glm::fvec4(settings.aoAttenuation, settings.aoBias, float(layers),
			settings.bentNormalStrength);
	shellData_->shellDirection = glm::fvec4(options.displacementDirection, 0.0f);
	shellBuffer_.update(0, static_cast<std::uint32_t>(sizeof(ShellUniforms)), shellData_.get());
	*shadowProjection_ = lightViewProjection;
	shadowProjectionBuffer_.update(0, static_cast<std::uint32_t>(sizeof(glm::mat4)),
								shadowProjection_.get());

	CommandBuffer& commands = factory_->commands();
	RenderPassScope pass = shadowTarget.beginPass(commands, options.pass);
	const float height = static_cast<float>(shadowTarget.height());
	const PixelRect viewport = factory_->conventions().halRect(
		PixelRect { 0.0f, 0.0f, static_cast<float>(shadowTarget.width()), height }, height);
	KldOopDetail::setViewport(commands, viewport.x, viewport.y, viewport.width, viewport.height,
							  0.0f, 1.0f);

	Material::RenderState state;
	state.cull = Kld::CullMode::NoCulling;
	stateCache_.reset();
	stateCache_.record(commands, state,
					   factory_->conventions().frontFace(Kld::FrontFace::CounterClockwise));

	commands.push({ Kld::Opcode::BindPipeline, { .opBindPipeline = { shadowPipeline_.id() } } });
	Gfx::recordBind(commands, mesh);
	recordBindVertexStream(commands, instanceStream_.id(),
							   static_cast<std::uint32_t>(sizeof(float)), 1u, 1u);
	commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { 0, frameBuffer_.id(), 0,
											   static_cast<std::uint32_t>(sizeof(FrameUniforms)) } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { 1, shellBuffer_.id(), 0,
											   static_cast<std::uint32_t>(sizeof(ShellUniforms)) } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { 3, shadowProjectionBuffer_.id(), 0,
											   static_cast<std::uint32_t>(sizeof(glm::mat4)) } } });
	MeshDrawRange draw = range;
	draw.instanceCount = layers;
	Gfx::recordDrawInstanced(commands, mesh, draw, 0u);
}

} // namespace Gfx
} // namespace Lotte
