#include <Lotte/GFX/LteWaterPass.hpp>
#include <Lotte/GFX/LteOcean.hpp>
#include <algorithm>
#include <array>
#include <memory>
#include <stdexcept>
#include <vector>

namespace Lotte {
namespace Gfx {
namespace {

/// @brief Heap layout block: the water create op keeps pointers into it until submission.
struct WaterPipelineLayout {
	std::array<Kld::ShaderBinaryDescriptor, 2> binaries {};
	std::vector<Kld::AttributeDescriptor> attributes;
	Kld::VertexDescriptor vertexInput {};
	std::array<Kld::UniformBufferBindingLayout, 4> uniformBuffers { {
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(FrameUniforms)),
			Kld::ShaderStage::Vertex },
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(FrameUniforms)),
			Kld::ShaderStage::Fragment },
		Kld::UniformBufferBindingLayout { 1, static_cast<std::uint32_t>(sizeof(WaterConstants)),
			Kld::ShaderStage::Vertex },
		Kld::UniformBufferBindingLayout { 1, static_cast<std::uint32_t>(sizeof(WaterConstants)),
			Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::SampledTextureBindingLayout, 11> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 7, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 8, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 9, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 11, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 10, Kld::TextureBindingType::TextureCube, 1,
			Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 14, Kld::TextureBindingType::ArrayTexture2D, 1,
			Kld::ShaderStage::Vertex },
		Kld::SampledTextureBindingLayout { 14, Kld::TextureBindingType::ArrayTexture2D, 1,
			Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 15, Kld::TextureBindingType::ArrayTexture2D, 1,
			Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 16, Kld::TextureBindingType::ArrayTexture2D, 1,
			Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 17, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::SamplerBindingLayout, 4> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Fragment },
		Kld::SamplerBindingLayout { 1, 1, Kld::ShaderStage::Vertex },
		Kld::SamplerBindingLayout { 1, 1, Kld::ShaderStage::Fragment },
		Kld::SamplerBindingLayout { 6, 1, Kld::ShaderStage::Fragment },
	} };
	Kld::PipelineBindingLayout binding {};
};

/// @brief Builds one pipeline layout for the shared vertex stage and @p fragmentShader.
std::shared_ptr<WaterPipelineLayout> makeWaterLayout(ResourceFactory& factory,
	const char* fragmentShader)
{
	auto layout = std::make_shared<WaterPipelineLayout>();
	layout->binaries[0] = embeddedShader("water.vert").descriptor();
	layout->binaries[1] = embeddedShader(fragmentShader).descriptor();
	const VertexLayout vertexLayout =
		VertexLayoutBuilder {}.with(VertexChannel::Position).build();
	layout->attributes.assign(vertexLayout.attributes().begin(), vertexLayout.attributes().end());
	layout->vertexInput.stride = vertexLayout.stride();
	layout->vertexInput.descriptors = layout->attributes;
	layout->binding.uniformBuffers = layout->uniformBuffers.data();
	layout->binding.uniformBufferCount = 4u;
	layout->binding.sampledTextures = layout->textures.data();
	layout->binding.sampledTextureCount = 11u;
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = 4u;
	factory.retain(layout);
	return layout;
}

/// @brief Heap layout block for the four-stage distance-tessellated water pipeline.
struct WaterTessPipelineLayout {
	std::array<Kld::ShaderBinaryDescriptor, 4> binaries {};
	std::vector<Kld::AttributeDescriptor> attributes;
	Kld::VertexDescriptor vertexInput {};
	std::array<Kld::UniformBufferBindingLayout, 6> uniformBuffers { {
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(FrameUniforms)),
			Kld::ShaderStage::TessControl },
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(FrameUniforms)),
			Kld::ShaderStage::TessEvaluation },
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(FrameUniforms)),
			Kld::ShaderStage::Fragment },
		Kld::UniformBufferBindingLayout { 1, static_cast<std::uint32_t>(sizeof(WaterConstants)),
			Kld::ShaderStage::TessControl },
		Kld::UniformBufferBindingLayout { 1, static_cast<std::uint32_t>(sizeof(WaterConstants)),
			Kld::ShaderStage::TessEvaluation },
		Kld::UniformBufferBindingLayout { 1, static_cast<std::uint32_t>(sizeof(WaterConstants)),
			Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::SampledTextureBindingLayout, 11> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 7, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 8, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 9, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 11, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 10, Kld::TextureBindingType::TextureCube, 1,
			Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 14, Kld::TextureBindingType::ArrayTexture2D, 1,
			Kld::ShaderStage::TessEvaluation },
		Kld::SampledTextureBindingLayout { 14, Kld::TextureBindingType::ArrayTexture2D, 1,
			Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 15, Kld::TextureBindingType::ArrayTexture2D, 1,
			Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 16, Kld::TextureBindingType::ArrayTexture2D, 1,
			Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 17, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::SamplerBindingLayout, 4> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Fragment },
		Kld::SamplerBindingLayout { 1, 1, Kld::ShaderStage::TessEvaluation },
		Kld::SamplerBindingLayout { 1, 1, Kld::ShaderStage::Fragment },
		Kld::SamplerBindingLayout { 6, 1, Kld::ShaderStage::Fragment },
	} };
	Kld::PipelineBindingLayout binding {};
};

/// @brief Builds one tessellated pipeline layout for @p fragmentShader.
std::shared_ptr<WaterTessPipelineLayout> makeWaterTessLayout(ResourceFactory& factory,
	const char* fragmentShader)
{
	auto layout = std::make_shared<WaterTessPipelineLayout>();
	layout->binaries[0] = embeddedShader("water_tess.vert").descriptor();
	layout->binaries[1] = embeddedShader("water_tess.hull").descriptor();
	layout->binaries[2] = embeddedShader("water_tess.domain").descriptor();
	layout->binaries[3] = embeddedShader(fragmentShader).descriptor();
	const VertexLayout vertexLayout =
		VertexLayoutBuilder {}.with(VertexChannel::Position).build();
	layout->attributes.assign(vertexLayout.attributes().begin(), vertexLayout.attributes().end());
	layout->vertexInput.stride = vertexLayout.stride();
	layout->vertexInput.descriptors = layout->attributes;
	layout->binding.uniformBuffers = layout->uniformBuffers.data();
	layout->binding.uniformBufferCount = 6u;
	layout->binding.sampledTextures = layout->textures.data();
	layout->binding.sampledTextureCount = 11u;
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = 4u;
	factory.retain(layout);
	return layout;
}

} // namespace

MeshData waterGridMesh(std::uint32_t divisions, float extent)
{
	const std::uint32_t cells = std::max(divisions, 1u);
	const float side = std::max(extent, 1.0f);
	MeshData mesh { VertexLayoutBuilder {}.with(VertexChannel::Position).build() };
	const float step = side / float(cells);
	const float origin = -0.5f * side;
	for (std::uint32_t row = 0; row <= cells; ++row) {
		for (std::uint32_t column = 0; column <= cells; ++column) {
			const float position[3] { origin + float(column) * step, 0.0f,
				origin + float(row) * step };
			const std::uint32_t index = mesh.pushVertex();
			(void)mesh.setVertexChannel(index, VertexChannel::Position, position);
		}
	}
	mesh.openSubmesh();
	std::vector<std::uint32_t> indices;
	indices.reserve(std::size_t(cells) * cells * 6u);
	const auto vertexAt = [cells](std::uint32_t column, std::uint32_t row) {
		return row * (cells + 1u) + column;
	};
	for (std::uint32_t row = 0; row < cells; ++row) {
		for (std::uint32_t column = 0; column < cells; ++column) {
			const std::uint32_t p00 = vertexAt(column, row);
			const std::uint32_t p10 = vertexAt(column + 1u, row);
			const std::uint32_t p01 = vertexAt(column, row + 1u);
			const std::uint32_t p11 = vertexAt(column + 1u, row + 1u);
			indices.push_back(p00);
			indices.push_back(p01);
			indices.push_back(p10);
			indices.push_back(p10);
			indices.push_back(p01);
			indices.push_back(p11);
		}
	}
	mesh.appendIndices(indices);
	mesh.closeSubmesh();
	return mesh;
}

WaterPass::WaterPass() = default;
WaterPass::~WaterPass() = default;
WaterPass::WaterPass(WaterPass&&) noexcept = default;
WaterPass& WaterPass::operator=(WaterPass&&) noexcept = default;

WaterPass WaterPass::create(ResourceFactory& factory)
{
	static_assert(sizeof(WaterConstants) == 160,
			"the water block must stay one 160-byte uniform block");
	WaterPass pass;
	pass.factory_ = &factory;
	const auto layout = makeWaterLayout(factory, "water.frag");
	pass.pipeline_ = factory.createPipeline("LotteWater", layout->binaries.data(), 2u,
		&layout->vertexInput, &layout->binding);
	const auto surfaceLayout = makeWaterLayout(factory, "water_surface.frag");
	pass.surfacePipeline_ = factory.createPipeline("LotteWaterSurface",
		surfaceLayout->binaries.data(), 2u, &surfaceLayout->vertexInput, &surfaceLayout->binding);
	const bool canTessellate = (factory.device() == nullptr)
		|| factory.device()->capabilities().supportsTessellation;
	if (canTessellate) {
		const auto tessLayout = makeWaterTessLayout(factory, "water.frag");
		pass.tessPipeline_ = factory.createPipeline("LotteWaterTess",
			tessLayout->binaries.data(), 4u, &tessLayout->vertexInput, &tessLayout->binding,
			nullptr, 3u);
		const auto tessSurfaceLayout = makeWaterTessLayout(factory, "water_surface.frag");
		pass.tessSurfacePipeline_ = factory.createPipeline("LotteWaterTessSurface",
			tessSurfaceLayout->binaries.data(), 4u, &tessSurfaceLayout->vertexInput,
			&tessSurfaceLayout->binding, nullptr, 3u);
	}
	pass.frameData_ = std::make_shared<FrameUniforms>();
	pass.frameBuffer_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(FrameUniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.frameData_.get(), pass.frameData_);
	pass.constantsData_ = std::make_shared<WaterConstants>();
	pass.constantsBuffer_ = factory.createBuffer(
		static_cast<std::uint32_t>(sizeof(WaterConstants)), Kld::BUFFER_USAGE_UNIFORM,
		pass.constantsData_.get(), pass.constantsData_);
	// Trilinear: the cascade arrays carry the mip chain `OceanFftPass` generates, and both the
	// vertex stage (`SampleLevel` at `cascade + displacement.w`) and the fragment stage
	// (`Sample`) read it.
	pass.waterSampler_ = factory.createSampler(Kld::SamplerFiltering::LINEAR_MIPMAP_LINEAR,
		Kld::SamplerWrapping::REPEAT);
	pass.environmentSampler_ = factory.createSampler(Kld::SamplerFiltering::LINEAR_MIPMAP_LINEAR,
		Kld::SamplerWrapping::CLAMP_TO_EDGE);
	pass.shadowSampler_ = factory.createSampler(Kld::SamplerFiltering::NEAREST,
		Kld::SamplerWrapping::CLAMP_TO_EDGE);
	// A black 1x1 cube keeps the environment binding valid when the caller has no sky.
	{
		Lotte::Texture cube = Lotte::KldOopDetail::createTextureCube(factory.commands(),
			Kld::TextureFormat::RGBA8U, 1, false, 1);
		const std::array<Kld::TextureCubeFace, 6> faces {
			Kld::TextureCubeFace::PositiveX, Kld::TextureCubeFace::NegativeX,
			Kld::TextureCubeFace::PositiveY, Kld::TextureCubeFace::NegativeY,
			Kld::TextureCubeFace::PositiveZ, Kld::TextureCubeFace::NegativeZ,
		};
		for (const Kld::TextureCubeFace face : faces) {
			cube.updateCubeFace(face, Kld::TextureFormat::RGBA8U, 0, 0, 0, 1, 1,
				pass.blackPixel_.data());
		}
		pass.environmentFallback_ = std::move(cube);
	}
	// A 1x1 "fully lit" depth texel keeps the shadow bindings valid without a map.
	pass.shadowFallback_ = factory.createTexture2D(Kld::TextureFormat::R32F, 1, 1,
		pass.whiteDepth_.data());
	// A 1x1 zero foam texel and a 1x1 black reflection texel keep those bindings valid when the
	// caller has no foam array or no screen-space reflection target.
	pass.foamFallback_ = factory.createTexture2D(Kld::TextureFormat::R32F, 1, 1,
		pass.zeroFoam_.data());
	pass.reflectionFallback_ = factory.createTexture2D(Kld::TextureFormat::RGBA8U, 1, 1,
		pass.blackPixels_.data());
	return pass;
}

bool WaterPass::isValid() const noexcept
{
	return factory_ != nullptr && pipeline_.id() != 0 && surfacePipeline_.id() != 0;
}

void WaterPass::record(const RenderTarget& target, const FrameUniforms& frame,
		Kld::HandleId displacementTexture, Kld::HandleId slopeTexture, const MeshView& mesh,
		const MeshDrawRange& range, const WaterDrawOptions& options)
{
	recordWater(target, frame, displacementTexture, slopeTexture, mesh, range, options, false);
}

void WaterPass::recordSurface(const RenderTarget& target, const FrameUniforms& frame,
		Kld::HandleId displacementTexture, Kld::HandleId slopeTexture, const MeshView& mesh,
		const MeshDrawRange& range, const WaterDrawOptions& options)
{
	recordWater(target, frame, displacementTexture, slopeTexture, mesh, range, options, true);
}

void WaterPass::recordWater(const RenderTarget& target, const FrameUniforms& frame,
		Kld::HandleId displacementTexture, Kld::HandleId slopeTexture, const MeshView& mesh,
		const MeshDrawRange& range, const WaterDrawOptions& options, bool surface)
{
	if (!isValid()) {
		throw std::logic_error("WaterPass: the pass is invalid");
	}
	if (!target.isValid()) {
		throw std::logic_error("WaterPass: the target is invalid");
	}
	if (displacementTexture == 0 || slopeTexture == 0) {
		throw std::invalid_argument("WaterPass: the cascade arrays are missing");
	}
	if (!mesh.isValid() || range.indexCount == 0u) {
		return;
	}
	const std::uint32_t cascades = std::clamp(options.cascades, 1u, 4u);
	const Material::WaterSettings& settings = options.settings;
	OceanSettings ocean;
	ocean.patchSize = std::max(options.patchSize, 1.0e-3f);
	*constantsData_ = WaterConstants {};
	constantsData_->cascadeTiles = glm::fvec4(1.0f / oceanCascadePatchSize(0u, ocean),
		1.0f / oceanCascadePatchSize(1u, ocean), 1.0f / oceanCascadePatchSize(2u, ocean),
		1.0f / oceanCascadePatchSize(3u, ocean));
	constantsData_->displacement = glm::fvec4(settings.displacementScale,
		settings.displacementFadeDistance, settings.displacementDepthAttenuation,
		options.vertexLodBias);
	constantsData_->normal = glm::fvec4(settings.normalStrength, settings.normalDepthAttenuation,
		settings.foamDepthAttenuation, settings.foamStrength);
	constantsData_->scatter = glm::fvec4(settings.scatterStrength,
		settings.wavePeakScatterStrength, settings.scatterShadowStrength, settings.bubbleDensity);
	constantsData_->surface = glm::fvec4(settings.environmentStrength, settings.roughness,
		settings.foamRoughness, options.reflectionStrength);
	constantsData_->scatterColour = glm::fvec4(settings.scatterColour, 0.0f);
	constantsData_->bubbleColour = glm::fvec4(settings.bubbleColour, 0.0f);
	constantsData_->foamColour = glm::fvec4(settings.foamColour,
		std::clamp(options.tessMaxFactor, 1.0f, 64.0f));
	constantsData_->counts = glm::uvec4(cascades, options.foamTexture != 0u ? 1u : 0u, 0u, 0u);
	constantsData_->texelSize = glm::fvec4(
		target.width() > 0 ? 1.0f / static_cast<float>(target.width()) : 0.0f,
		target.height() > 0 ? 1.0f / static_cast<float>(target.height()) : 0.0f,
		std::max(options.tessMinEdgeLength, 1.0e-3f),
		std::max(options.tessDistanceScale, 0.0f));
	*frameData_ = frame;
	frameBuffer_.update(0, static_cast<std::uint32_t>(sizeof(FrameUniforms)), frameData_.get());
	constantsBuffer_.update(0, static_cast<std::uint32_t>(sizeof(WaterConstants)),
		constantsData_.get());

	CommandBuffer& commands = factory_->commands();
	RenderPassScope pass = target.beginPass(commands, options.pass);
	const float height = static_cast<float>(target.height());
	const PixelRect viewport = factory_->conventions().halRect(
		PixelRect { 0.0f, 0.0f, static_cast<float>(target.width()), height }, height);
	KldOopDetail::setViewport(commands, viewport.x, viewport.y, viewport.width, viewport.height,
		0.0f, 1.0f);
	Material::RenderState state;
	if (options.doubleSided) {
		state.cull = Kld::CullMode::NoCulling;
	}
	const bool useTess = options.dynamicTessellation && supportsTessellation()
		&& range.indexCount >= 3u;
	stateCache_.reset();
	stateCache_.record(commands, state,
		factory_->conventions().frontFace(Kld::FrontFace::CounterClockwise));
	const Kld::HandleId activePipeline = useTess
		? (surface ? tessSurfacePipeline_ : tessPipeline_).id()
		: (surface ? surfacePipeline_ : pipeline_).id();
	commands.push({ Kld::Opcode::BindPipeline,
		{ .opBindPipeline = { activePipeline } } });
	recordBind(commands, mesh);
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 0, frameBuffer_.id(), 0,
			static_cast<std::uint32_t>(sizeof(FrameUniforms)) } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 1, constantsBuffer_.id(), 0,
			static_cast<std::uint32_t>(sizeof(WaterConstants)) } } });
	// Cascade arrays: `OceanFftPass`'s displacement (slot 14) and slopes (slot 15).
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 14, displacementTexture, Kld::TextureBindingType::ArrayTexture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 15, slopeTexture, Kld::TextureBindingType::ArrayTexture2D } } });
	const Kld::HandleId environment = options.environmentCube != 0
		? options.environmentCube : environmentFallback_->id();
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 10, environment, Kld::TextureBindingType::TextureCube } } });
	// The foam array (`OceanFftPass::foamTexture()` when bound, else a 1x1 zero fallback) and the
	// screen-space reflection target (else a 1x1 black fallback, with a zero strength).
	const Kld::HandleId foam = options.foamTexture != 0u ? options.foamTexture : foamFallback_->id();
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 16, foam, Kld::TextureBindingType::ArrayTexture2D } } });
	const Kld::HandleId reflection = options.reflectionTexture != 0u
		? options.reflectionTexture : reflectionFallback_->id();
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 17, reflection, Kld::TextureBindingType::Texture2D } } });
	const Kld::HandleId shadow = options.shadowMap != 0 ? options.shadowMap : shadowFallback_->id();
	const Kld::HandleId shadow1 = options.shadowMap1 != 0 ? options.shadowMap1 : shadowFallback_->id();
	const Kld::HandleId shadow2 = options.shadowMap2 != 0 ? options.shadowMap2 : shadowFallback_->id();
	const Kld::HandleId spot = options.spotShadowMap != 0 ? options.spotShadowMap
		: shadowFallback_->id();
	const Kld::HandleId pointAtlas = options.pointShadowAtlas != 0 ? options.pointShadowAtlas
		: shadowFallback_->id();
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, shadow, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 7, shadow1, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 8, shadow2, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 9, spot, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 11, pointAtlas, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, shadowSampler_.id() } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 1, waterSampler_.id() } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 6, environmentSampler_.id() } } });
	MeshDrawRange draw = range;
	draw.instanceCount = 1u;
	if (useTess) {
		commands.push({ Kld::Opcode::DrawPatches, { .opDrawPatches = {
			mesh.indexBuffer, draw.indexOffset, static_cast<std::int32_t>(draw.vertexOffset),
			0u, draw.indexCount / 3u, 3u } } });
	} else {
		recordDraw(commands, mesh, draw);
	}
}

} // namespace Gfx
} // namespace Lotte
