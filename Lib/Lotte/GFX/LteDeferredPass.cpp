#include <Lotte/GFX/LteDeferredPass.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteVertexFormat.hpp>
#include <Lotte/GFX/LteWriteableTexture2D.hpp>
#include <Lotte/Material/LteLtc.hpp>
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace Lotte {
namespace Gfx {

namespace {

/** @brief Canonical 6-attribute vertex layout matching `lambert.vert.hlsl` and `MeshData`. */
VertexLayout canonicalDeferredLayout()
{
	return VertexLayoutBuilder {}
		.with(VertexChannel::Position)
		.with(VertexChannel::Normal)
		.with(VertexChannel::Tangent)
		.with(VertexChannel::Colour0)
		.with(VertexChannel::TexCoord0)
		.with(VertexChannel::TexCoord1)
		.build();
}

Lotte::Texture makeSolid1x1(ResourceFactory& factory, std::uint8_t r, std::uint8_t g,
							std::uint8_t b, std::uint8_t a)
{
	const std::array<std::uint8_t, 4> pixel { r, g, b, a };
	auto payload = std::make_shared<std::array<std::uint8_t, 4>>(pixel);
	const void* data = payload->data();
	factory.retain(std::move(payload));
	return factory.createTexture2D(Kld::TextureFormat::RGBA8U, 1u, 1u, data);
}

GpuPunctualLight packPunctualLight(const Material::PunctualLight& light) noexcept
{
	GpuPunctualLight gpu;
	gpu.positionRange = glm::fvec4(light.position, light.intensity);
	gpu.colourIntensity = glm::fvec4(light.colour, light.range);
	const bool isSpot = (light.kind == Material::LightKind::Spot);
	gpu.directionKind = glm::fvec4(light.direction, isSpot ? 1.0f : 0.0f);
	gpu.cone = glm::fvec4(std::cos(light.innerConeRadians),
						  std::cos(light.outerConeRadians), 0.0f, 0.0f);
	return gpu;
}

} // namespace

GBufferEncoded packGBuffer(const GBufferSample& sample) noexcept
{
	GBufferEncoded out;
	const glm::vec3 n = Material::normalizeOr(sample.normal, glm::vec3(0.0f, 1.0f, 0.0f));
	out.rt0 = glm::fvec4(glm::clamp(sample.albedo, 0.0f, 1.0f),
						 Elv::Util::clamp01(sample.metallic));
	out.rt1 = glm::fvec4(n * 0.5f + 0.5f,
						 std::clamp(sample.roughness, Material::kMinRoughness, 1.0f));
	out.rt2 = glm::fvec4(glm::max(sample.emissive, glm::vec3(0.0f)),
						 Elv::Util::clamp01(sample.ambientOcclusion));
	out.rt3 = glm::fvec4(sample.baseUv, sample.unlit ? 1.0f : 0.0f, 0.0f);
	return out;
}

GBufferSample unpackGBuffer(const GBufferEncoded& encoded) noexcept
{
	GBufferSample out;
	out.albedo = glm::clamp(glm::vec3(encoded.rt0), 0.0f, 1.0f);
	out.metallic = Elv::Util::clamp01(encoded.rt0.w);
	out.normal = Material::normalizeOr(glm::vec3(encoded.rt1) * 2.0f - 1.0f,
									   glm::vec3(0.0f, 1.0f, 0.0f));
	out.roughness = std::clamp(encoded.rt1.w, Material::kMinRoughness, 1.0f);
	out.emissive = glm::max(glm::vec3(encoded.rt2), glm::vec3(0.0f));
	out.ambientOcclusion = Elv::Util::clamp01(encoded.rt2.w);
	out.baseUv = glm::fvec2(encoded.rt3.x, encoded.rt3.y);
	out.unlit = encoded.rt3.z > 0.5f;
	return out;
}

glm::vec3 shadeDeferredSample(const GBufferSample& sample,
							  const glm::vec3& worldPosition,
							  const glm::vec3& cameraPosition,
							  const Material::LightSet& sun,
							  std::span<const Material::PunctualLight> lights) noexcept
{
	if (sample.unlit) {
		return sample.albedo + sample.emissive;
	}
	Material::SurfaceInputs surface;
	surface.worldPosition = worldPosition;
	surface.geometricNormal = Material::normalizeOr(sample.normal, glm::vec3(0.0f, 1.0f, 0.0f));
	surface.albedo = sample.albedo;
	surface.viewDirection = Material::normalizeOr(cameraPosition - worldPosition,
												  glm::vec3(0.0f, 0.0f, 1.0f));
	surface.unlit = false;

	Material::MaterialSample mat;
	mat.metallic = Elv::Util::clamp01(sample.metallic);
	mat.roughness = std::clamp(sample.roughness, Material::kMinRoughness, 1.0f);

	Material::LightSet modulatedSun = sun;
	modulatedSun.ambient = sun.ambient * Material::multiBounceAO(sample.ambientOcclusion, sample.albedo);
	glm::vec3 radiance = Material::shadePbr(surface, modulatedSun, mat);
	if (!lights.empty()) {
		radiance += Material::shadePunctualLights(surface, lights, mat);
	}
	radiance += sample.emissive;
	return radiance;
}

bool isDeferredGBufferEligible(const FrameUniforms& frame,
							   const Material::SurfaceConstants& /*surface*/,
							   const MaterialSurfaceUniforms& m,
							   const MaterialTextureHandles& textures,
							   bool ssdEnabled) noexcept
{
	if (ssdEnabled) {
		return false;
	}
	// Frame-level features handled only by the forward uber-shader.
	if ((frame.probeBoundsMin.w > 0.5f && frame.probeCounts.x > 0.5f)
		|| frame.probeCounts.w > 0.5f
		|| frame.alphaTestParameters.x > 0.5f) {
		return false;
	}
	// Extended material lobes / properties not represented in the 4-MRT G-buffer.
	if (m.clearcoat.x > 0.0f
		|| m.sheen.x > 0.0f || m.sheen.y > 0.0f || m.sheen.z > 0.0f
		|| m.transmission.x > 0.0f || m.transmission.y > 0.0f || m.transmission.w > 0.0f
		|| m.anisotropy.x > 0.0f
		|| m.scatter.w > 0.0f || textures.multiscatterColour != 0u
		|| std::abs(m.surface.x - 1.5f) > 0.01f
		|| m.surface.y > 0.0f
		|| m.surface.w > 0.0f || textures.heightMap != 0u
		|| std::abs(m.specular.x - 1.0f) > 1e-3f
		|| std::abs(m.specular.y - 1.0f) > 1e-3f
		|| std::abs(m.specular.z - 1.0f) > 1e-3f
		|| std::abs(m.specular.w - 1.0f) > 1e-3f
		|| textures.specular != 0u
		|| textures.specularColour != 0u
		|| (m.detail.z >= 0.5f && ((m.detail.x > 0.0f && textures.detail != 0u)
			|| (m.detail.w > 0.0f && textures.detailNormal != 0u)))
		|| (m.macro.x > 0.0f && textures.macro != 0u)
		|| m.portal.x > 0.5f) {
		return false;
	}
	const std::uint32_t shaderFlags = static_cast<std::uint32_t>(std::max(m.surface.z, 0.0f) + 0.5f);
	if ((shaderFlags & 256u) != 0u) {
		return false;
	}
	for (std::size_t s = 0u; s < Material::MaterialUniformSlotCount; ++s) {
		if (m.uvRow0[s] != glm::fvec4(1.0f, 0.0f, 0.0f, 0.0f)
			|| m.uvRow1[s] != glm::fvec4(0.0f, 1.0f, 0.0f, 0.0f)) {
			return false;
		}
	}
	return true;
}

struct DeferredPass::GBufferLayout {
	Pipeline shaderProgram;
	std::vector<Kld::ShaderBinaryDescriptor> binaries;
	Kld::VertexDescriptor vertexInput {};
	std::array<Kld::UniformBufferBindingLayout, 3> uniformBuffers { {
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(FrameUniforms)),
										  Kld::ShaderStage::Vertex },
		Kld::UniformBufferBindingLayout { 1, static_cast<std::uint32_t>(sizeof(DeferredSurfaceUniforms)),
										  Kld::ShaderStage::Fragment },
		Kld::UniformBufferBindingLayout { 4, static_cast<std::uint32_t>(sizeof(ObjectUniforms)),
										  Kld::ShaderStage::Vertex },
	} };
	std::array<Kld::SampledTextureBindingLayout, 5> sampledTextures { {
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 2, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 3, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 4, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 5, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 1, 1, Kld::ShaderStage::Fragment },
	} };
	Kld::PipelineBindingLayout binding {};
};

struct DeferredPass::GBufferMorphLayout {
	Pipeline shaderProgram;
	std::vector<Kld::ShaderBinaryDescriptor> binaries;
	Kld::VertexDescriptor vertexInput {};
	std::array<Kld::UniformBufferBindingLayout, 4> uniformBuffers { {
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(FrameUniforms)),
										  Kld::ShaderStage::Vertex },
		Kld::UniformBufferBindingLayout { 1, static_cast<std::uint32_t>(sizeof(DeferredSurfaceUniforms)),
										  Kld::ShaderStage::Fragment },
		Kld::UniformBufferBindingLayout { 4, static_cast<std::uint32_t>(sizeof(ObjectUniforms)),
										  Kld::ShaderStage::Vertex },
		Kld::UniformBufferBindingLayout { 5, static_cast<std::uint32_t>(sizeof(MorphUniforms)),
										  Kld::ShaderStage::Vertex },
	} };
	std::array<Kld::SampledTextureBindingLayout, 5> sampledTextures { {
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 2, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 3, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 4, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 5, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::StorageBufferBindingLayout, 1> storageBuffers { {
		Kld::StorageBufferBindingLayout { 6, 0u, Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Vertex },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 1, 1, Kld::ShaderStage::Fragment },
	} };
	Kld::PipelineBindingLayout binding {};
};

struct DeferredPass::GBufferInstancedLayout {
	Pipeline shaderProgram;
	std::vector<Kld::ShaderBinaryDescriptor> binaries;
	Kld::VertexDescriptor vertexInput {};
	std::array<Kld::UniformBufferBindingLayout, 3> uniformBuffers { {
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(FrameUniforms)),
										  Kld::ShaderStage::Vertex },
		Kld::UniformBufferBindingLayout { 1, static_cast<std::uint32_t>(sizeof(DeferredSurfaceUniforms)),
										  Kld::ShaderStage::Fragment },
		Kld::UniformBufferBindingLayout { 4, static_cast<std::uint32_t>(sizeof(ObjectUniforms)),
										  Kld::ShaderStage::Vertex },
	} };
	std::array<Kld::SampledTextureBindingLayout, 5> sampledTextures { {
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 2, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 3, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 4, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 5, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::StorageBufferBindingLayout, 1> storageBuffers { {
		Kld::StorageBufferBindingLayout { 1, 0u, Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Vertex },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 1, 1, Kld::ShaderStage::Fragment },
	} };
	Kld::PipelineBindingLayout binding {};
};

DeferredShadowInputs DeferredShadowInputs::fromFrame(
	const FrameUniforms& frame,
	Kld::HandleId cascadeAtlasOrMap0,
	Kld::HandleId spotShadowAtlas,
	Kld::HandleId pointShadowAtlas,
	Kld::HandleId cascadeMap1,
	Kld::HandleId cascadeMap2) noexcept
{
	DeferredShadowInputs out;
	out.directionalMap0 = cascadeAtlasOrMap0;
	out.directionalMap1 = cascadeMap1;
	out.directionalMap2 = cascadeMap2;
	out.spotAtlas = spotShadowAtlas;
	out.pointAtlas = pointShadowAtlas;
	out.ambientShadowStrength = frame.ambient.w;

	out.uniforms.lightViewProjection = frame.lightViewProjection;
	out.uniforms.lightViewProjection1 = frame.lightViewProjection1;
	out.uniforms.lightViewProjection2 = frame.lightViewProjection2;
	out.uniforms.shadowParameters = frame.shadowParameters;
	out.uniforms.shadowCascadeSplits = frame.shadowCascadeSplits;
	out.uniforms.shadowAtlas = frame.shadowAtlas;
	out.uniforms.shadowQuality = frame.shadowQuality;
	out.uniforms.shadowFilterParameters = frame.shadowFilterParameters;
	out.uniforms.spotShadowArrayParameters = frame.spotShadowArrayParameters;
	out.uniforms.spotShadowViewProjections = frame.spotShadowViewProjections;
	out.uniforms.pointShadowArrayParameters = frame.pointShadowArrayParameters;
	out.uniforms.pointShadowViewProjections = frame.pointShadowViewProjections;

	if (out.directionalMap0 == 0) {
		out.uniforms.shadowParameters.x = 0.0f;
	}
	if (out.spotAtlas == 0) {
		for (glm::fvec4& params : out.uniforms.spotShadowArrayParameters) {
			params.x = 0.0f;
		}
	}
	if (out.pointAtlas == 0) {
		for (glm::fvec4& params : out.uniforms.pointShadowArrayParameters) {
			params.x = 0.0f;
		}
	}
	return out;
}

DeferredEnvironmentInputs DeferredEnvironmentInputs::fromFrame(
	const FrameUniforms& frame,
	Kld::HandleId environmentCubeHandle,
	Kld::HandleId irradianceHandle,
	Kld::HandleId prefilteredHandle,
	Kld::HandleId brdfLutHandle,
	bool enableSkybox,
	float skyIntensity) noexcept
{
	DeferredEnvironmentInputs out;
	out.environmentCube = environmentCubeHandle;
	out.irradianceCube = irradianceHandle;
	out.prefilteredCube = prefilteredHandle;
	out.brdfLut = brdfLutHandle;
	out.environmentParameters = frame.environmentParameters;
	out.fogParameters = frame.fogParameters;
	out.skyboxIntensity = skyIntensity;
	out.renderSkybox = enableSkybox && (environmentCubeHandle != 0);

	if (environmentCubeHandle == 0) {
		out.environmentParameters.x = 0.0f;
	} else if (out.environmentParameters.x > 1.5f
		&& (irradianceHandle == 0 || prefilteredHandle == 0 || brdfLutHandle == 0)) {
		out.environmentParameters.x = 1.0f;
	}
	return out;
}

DeferredAreaLightUniforms DeferredAreaLightUniforms::fromLights(
	const PunctualLightBlock& lights) noexcept
{
	DeferredAreaLightUniforms out;
	out.areaCount.x = std::min<std::uint32_t>(lights.areaCount.x,
											  static_cast<std::uint32_t>(MaxAreaLights));
	out.areaPositionWidth = lights.areaPositionWidth;
	out.areaRightHeight = lights.areaRightHeight;
	out.areaUp = lights.areaUp;
	out.areaColour = lights.areaColour;
	return out;
}

struct DeferredPass::LightingLayout {
	ShaderBinary computeBinary;
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 14> sampledTextures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 2, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 3, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 4, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 5, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 6, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 7, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 8, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 9, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 10, Kld::TextureBindingType::TextureCube, 1, Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 11, Kld::TextureBindingType::ArrayTexture2D, 1, Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 12, Kld::TextureBindingType::ArrayTexture2D, 1, Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 13, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SamplerBindingLayout, 3> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Compute },
		Kld::SamplerBindingLayout { 1, 1, Kld::ShaderStage::Compute },
		Kld::SamplerBindingLayout { 2, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::UniformBufferBindingLayout, 3> uniformBuffers { {
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(DeferredLightingUniforms)),
										  Kld::ShaderStage::Compute },
		Kld::UniformBufferBindingLayout { 1, static_cast<std::uint32_t>(sizeof(DeferredShadowUniforms)),
										  Kld::ShaderStage::Compute },
		Kld::UniformBufferBindingLayout { 2, static_cast<std::uint32_t>(sizeof(DeferredAreaLightUniforms)),
										  Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageBufferBindingLayout, 4> storageBuffers { {
		Kld::StorageBufferBindingLayout { 0, 0u, Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 1, 0u, Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 2, 0u, Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 3,
			static_cast<std::uint32_t>(sizeof(glm::fvec4) * Material::LtcTable::Size
										   * Material::LtcTable::Size * 2u),
			Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 2> storageImages { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly, Kld::ShaderStage::Compute },
		Kld::StorageImageBindingLayout { 1, Kld::StorageAccess::WriteOnly, Kld::ShaderStage::Compute },
	} };
	Kld::PipelineBindingLayout binding {};
};

DeferredPass::DeferredPass() = default;
DeferredPass::~DeferredPass() = default;
DeferredPass::DeferredPass(DeferredPass&&) noexcept = default;
DeferredPass& DeferredPass::operator=(DeferredPass&&) noexcept = default;

DeferredPass DeferredPass::create(ResourceFactory& factory,
								  std::uint16_t width,
								  std::uint16_t height,
								  Kld::TextureFormat hdrFormat,
								  Kld::TextureFormat depthFormat)
{
	return DeferredPass::create(factory, width, height, DeferredShaderOverrides {}, hdrFormat,
								depthFormat);
}

DeferredPass DeferredPass::create(ResourceFactory& factory,
								  std::uint16_t width,
								  std::uint16_t height,
								  const ShaderLibrary& library,
								  const Material::CustomShaderSpec& spec,
								  Kld::TextureFormat hdrFormat,
								  Kld::TextureFormat depthFormat)
{
	DeferredShaderOverrides overrides;
	if (!spec.vertex.empty()) {
		overrides.gbufferVertex = library.require(spec.vertex, Kld::ShaderStage::Vertex);
	}
	if (!spec.fragment.empty()) {
		overrides.gbufferFragment = library.require(spec.fragment, Kld::ShaderStage::Fragment);
	}
	if (!spec.compute.empty()) {
		overrides.lightingCompute = library.require(spec.compute, Kld::ShaderStage::Compute);
	}
	return DeferredPass::create(factory, width, height, overrides, hdrFormat, depthFormat);
}

DeferredPass DeferredPass::create(ResourceFactory& factory,
								  std::uint16_t width,
								  std::uint16_t height,
								  const DeferredShaderOverrides& shaders,
								  Kld::TextureFormat hdrFormat,
								  Kld::TextureFormat depthFormat)
{
	if (width == 0 || height == 0) {
		throw std::invalid_argument("DeferredPass: target extent must be non-zero");
	}

	DeferredPass pass;
	pass.factory_ = &factory;
	pass.width_ = width;
	pass.height_ = height;

	RenderTargetDescription gbufDesc;
	gbufDesc.width = width;
	gbufDesc.height = height;
	gbufDesc.colorFormat = Kld::TextureFormat::RGBA8U;
	gbufDesc.extraColorFormats = {
		Kld::TextureFormat::RGBA16F,
		Kld::TextureFormat::RGBA16F,
		Kld::TextureFormat::RGBA16F,
	};
	gbufDesc.extraClearColors = {
		glm::fvec4(0.5f, 1.0f, 0.5f, 0.5f),
		glm::fvec4(0.0f, 0.0f, 0.0f, 1.0f),
		glm::fvec4(0.0f, 0.0f, 0.0f, 0.0f),
	};
	gbufDesc.sampleable = true;
	gbufDesc.storage = false;
	gbufDesc.depth = true;
	gbufDesc.depthFormat = depthFormat;
	gbufDesc.clearColor = glm::fvec4(0.0f, 0.0f, 0.0f, 0.0f);
	pass.gbuffer_ = RenderTarget::create(factory, gbufDesc);

	RenderTargetDescription litDesc;
	litDesc.width = width;
	litDesc.height = height;
	litDesc.colorFormat = hdrFormat;
	litDesc.extraColorFormats = {
		Kld::TextureFormat::RGBA16F,
		hdrFormat,
		Kld::TextureFormat::RGBA16F,
		Kld::TextureFormat::RGBA16F,
	};
	litDesc.extraClearColors = {
		glm::fvec4(0.0f),
		glm::fvec4(0.0f),
		glm::fvec4(0.0f),
		glm::fvec4(0.0f),
	};
	litDesc.externalColors = {
		0u,
		pass.gbuffer_.colorImage(1).id(),
		0u,
		0u,
		0u,
	};
	litDesc.sampleable = true;
	litDesc.storage = true;
	litDesc.depth = true;
	litDesc.depthFormat = depthFormat;
	litDesc.externalDepth = pass.gbuffer_.depthImage().id();
	litDesc.clearColor = glm::fvec4(0.0f);
	pass.litTarget_ = RenderTarget::create(factory, litDesc);

	const EmbeddedShader& vert = embeddedShader("lambert.vert");
	const EmbeddedShader& morphVert = embeddedShader("lambert_morph.vert");
	const EmbeddedShader& instVert = embeddedShader("lambert_instanced.vert");
	const EmbeddedShader& frag = embeddedShader("gbuffer.frag");
	ShaderBinary vertBin = shaders.gbufferVertex
		? *shaders.gbufferVertex
		: ShaderBinary(vert.stage, vert.wordSpan());
	ShaderBinary fragBin = shaders.gbufferFragment
		? *shaders.gbufferFragment
		: ShaderBinary(frag.stage, frag.wordSpan());
	ShaderBinary fragBinMorph = shaders.gbufferFragment
		? *shaders.gbufferFragment
		: ShaderBinary(frag.stage, frag.wordSpan());
	ShaderBinary fragBinInst = shaders.gbufferFragment
		? *shaders.gbufferFragment
		: ShaderBinary(frag.stage, frag.wordSpan());

	// Keep the owning Pipeline and descriptors inside the retained shared_ptr so
	// OpCreatePipeline's raw pointers stay valid until queue submission.
	auto gLayout = std::make_shared<GBufferLayout>();
	const VertexLayout vertexLayout = canonicalDeferredLayout();
	const std::span<const Kld::AttributeDescriptor> attrs = vertexLayout.attributes();
	gLayout->shaderProgram = Pipeline(
		{ std::move(vertBin), std::move(fragBin) },
		std::vector<Kld::AttributeDescriptor>(attrs.begin(), attrs.end()),
		vertexLayout.stride());
	gLayout->binaries = gLayout->shaderProgram.shaderDescriptors();
	gLayout->vertexInput = gLayout->shaderProgram.vertexInput();
	gLayout->binding.uniformBuffers = gLayout->uniformBuffers.data();
	gLayout->binding.uniformBufferCount = static_cast<std::uint32_t>(gLayout->uniformBuffers.size());
	gLayout->binding.sampledTextures = gLayout->sampledTextures.data();
	gLayout->binding.sampledTextureCount = static_cast<std::uint32_t>(gLayout->sampledTextures.size());
	gLayout->binding.samplers = gLayout->samplers.data();
	gLayout->binding.samplerCount = static_cast<std::uint32_t>(gLayout->samplers.size());
	factory.retain(gLayout);
	pass.gbufferLayout_ = gLayout;
	pass.gbufferPipeline_ = factory.createPipeline(
		"LotteDeferredGBuffer",
		gLayout->binaries.data(),
		static_cast<std::uint32_t>(gLayout->binaries.size()),
		&gLayout->vertexInput,
		&gLayout->binding);

	auto gmLayout = std::make_shared<GBufferMorphLayout>();
	gmLayout->shaderProgram = Pipeline(
		{ ShaderBinary(morphVert.stage, morphVert.wordSpan()), std::move(fragBinMorph) },
		std::vector<Kld::AttributeDescriptor>(attrs.begin(), attrs.end()),
		vertexLayout.stride());
	gmLayout->binaries = gmLayout->shaderProgram.shaderDescriptors();
	gmLayout->vertexInput = gmLayout->shaderProgram.vertexInput();
	gmLayout->binding.uniformBuffers = gmLayout->uniformBuffers.data();
	gmLayout->binding.uniformBufferCount = static_cast<std::uint32_t>(gmLayout->uniformBuffers.size());
	gmLayout->binding.sampledTextures = gmLayout->sampledTextures.data();
	gmLayout->binding.sampledTextureCount = static_cast<std::uint32_t>(gmLayout->sampledTextures.size());
	gmLayout->binding.storageBuffers = gmLayout->storageBuffers.data();
	gmLayout->binding.storageBufferCount = static_cast<std::uint32_t>(gmLayout->storageBuffers.size());
	gmLayout->binding.samplers = gmLayout->samplers.data();
	gmLayout->binding.samplerCount = static_cast<std::uint32_t>(gmLayout->samplers.size());
	factory.retain(gmLayout);
	pass.gbufferMorphLayout_ = gmLayout;
	pass.gbufferMorphPipeline_ = factory.createPipeline(
		"LotteDeferredGBufferMorph",
		gmLayout->binaries.data(),
		static_cast<std::uint32_t>(gmLayout->binaries.size()),
		&gmLayout->vertexInput,
		&gmLayout->binding);

	auto giLayout = std::make_shared<GBufferInstancedLayout>();
	giLayout->shaderProgram = Pipeline(
		{ ShaderBinary(instVert.stage, instVert.wordSpan()), std::move(fragBinInst) },
		std::vector<Kld::AttributeDescriptor>(attrs.begin(), attrs.end()),
		vertexLayout.stride());
	giLayout->binaries = giLayout->shaderProgram.shaderDescriptors();
	giLayout->vertexInput = giLayout->shaderProgram.vertexInput();
	giLayout->binding.uniformBuffers = giLayout->uniformBuffers.data();
	giLayout->binding.uniformBufferCount = static_cast<std::uint32_t>(giLayout->uniformBuffers.size());
	giLayout->binding.sampledTextures = giLayout->sampledTextures.data();
	giLayout->binding.sampledTextureCount = static_cast<std::uint32_t>(giLayout->sampledTextures.size());
	giLayout->binding.storageBuffers = giLayout->storageBuffers.data();
	giLayout->binding.storageBufferCount = static_cast<std::uint32_t>(giLayout->storageBuffers.size());
	giLayout->binding.samplers = giLayout->samplers.data();
	giLayout->binding.samplerCount = static_cast<std::uint32_t>(giLayout->samplers.size());
	factory.retain(giLayout);
	pass.gbufferInstancedLayout_ = giLayout;
	pass.gbufferInstancedPipeline_ = factory.createPipeline(
		"LotteDeferredGBufferInstanced",
		giLayout->binaries.data(),
		static_cast<std::uint32_t>(giLayout->binaries.size()),
		&giLayout->vertexInput,
		&giLayout->binding);

	pass.morphFallbackData_ = std::make_shared<glm::fvec4>(0.0f);
	pass.morphFallback_ = factory.createBuffer(
		static_cast<std::uint32_t>(sizeof(glm::fvec4)),
		Kld::BUFFER_USAGE_STORAGE, pass.morphFallbackData_.get(), pass.morphFallbackData_);
	const InstanceRecord identityInstance {};
	const std::array<glm::fvec4, InstanceTexels> packedIdentity =
		instanceTexels(std::span<const InstanceRecord>(&identityInstance, 1u)).size() == InstanceTexels
		? std::array<glm::fvec4, InstanceTexels> {
			glm::fvec4(1.0f, 0.0f, 0.0f, 0.0f),
			glm::fvec4(0.0f, 1.0f, 0.0f, 0.0f),
			glm::fvec4(0.0f, 0.0f, 1.0f, 0.0f),
			glm::fvec4(0.0f, 0.0f, 0.0f, 1.0f),
			glm::fvec4(1.0f, 1.0f, 1.0f, 1.0f),
		}
		: std::array<glm::fvec4, InstanceTexels> {};
	pass.instanceFallbackData_ = std::make_shared<std::vector<glm::fvec4>>(
		packedIdentity.begin(), packedIdentity.end());
	pass.instanceFallback_ = factory.createBuffer(
		static_cast<std::uint32_t>(pass.instanceFallbackData_->size() * sizeof(glm::fvec4)),
		Kld::BUFFER_USAGE_STORAGE, pass.instanceFallbackData_->data(),
		pass.instanceFallbackData_);

	const EmbeddedShader& comp = embeddedShader("deferred_lighting.comp");
	auto lLayout = std::make_shared<LightingLayout>();
	lLayout->computeBinary = shaders.lightingCompute
		? *shaders.lightingCompute
		: ShaderBinary(comp.stage, comp.wordSpan());
	lLayout->shader = lLayout->computeBinary.descriptor();
	lLayout->binding.sampledTextures = lLayout->sampledTextures.data();
	lLayout->binding.sampledTextureCount = static_cast<std::uint32_t>(lLayout->sampledTextures.size());
	lLayout->binding.samplers = lLayout->samplers.data();
	lLayout->binding.samplerCount = static_cast<std::uint32_t>(lLayout->samplers.size());
	lLayout->binding.uniformBuffers = lLayout->uniformBuffers.data();
	lLayout->binding.uniformBufferCount = static_cast<std::uint32_t>(lLayout->uniformBuffers.size());
	lLayout->binding.storageBuffers = lLayout->storageBuffers.data();
	lLayout->binding.storageBufferCount = static_cast<std::uint32_t>(lLayout->storageBuffers.size());
	lLayout->binding.storageImages = lLayout->storageImages.data();
	lLayout->binding.storageImageCount = static_cast<std::uint32_t>(lLayout->storageImages.size());
	factory.retain(lLayout);
	pass.lightingPipeline_ = factory.createComputePipeline(
		"LotteDeferredLighting", &lLayout->shader, &lLayout->binding);

	pass.linearSampler_ = factory.createSampler(Kld::SamplerFiltering::LINEAR,
												Kld::SamplerWrapping::CLAMP_TO_EDGE);
	pass.shadowSampler_ = factory.createSampler(Kld::SamplerFiltering::NEAREST,
												Kld::SamplerWrapping::CLAMP_TO_EDGE);
	pass.environmentSampler_ = factory.createSampler(Kld::SamplerFiltering::LINEAR_MIPMAP_LINEAR,
													 Kld::SamplerWrapping::CLAMP_TO_EDGE);
	pass.materialSampler_ = factory.createSampler(Kld::SamplerFiltering::LINEAR,
												  Kld::SamplerWrapping::REPEAT);
	pass.whiteFallback_ = makeSolid1x1(factory, 255, 255, 255, 255);
	pass.flatNormalFallback_ = makeSolid1x1(factory, 128, 128, 255, 255);
	pass.blackFallback_ = makeSolid1x1(factory, 0, 0, 0, 255);
	{
		auto depthOne = std::make_shared<float>(1.0f);
		const void* ptr = depthOne.get();
		factory.retain(std::move(depthOne));
		pass.shadowFallback_ = factory.createTexture2D(Kld::TextureFormat::R32F, 1u, 1u, ptr);
	}
	{
		auto blackFace = std::make_shared<std::array<std::uint8_t, 4>>(
			std::array<std::uint8_t, 4> { 0u, 0u, 0u, 255u });
		const void* facePtr = blackFace->data();
		factory.retain(std::move(blackFace));
		Lotte::Texture cube = Lotte::KldOopDetail::createTextureCube(
			factory.commands(), Kld::TextureFormat::RGBA8U, 1, false, 1);
		const std::array<Kld::TextureCubeFace, 6> faces {
			Kld::TextureCubeFace::PositiveX, Kld::TextureCubeFace::NegativeX,
			Kld::TextureCubeFace::PositiveY, Kld::TextureCubeFace::NegativeY,
			Kld::TextureCubeFace::PositiveZ, Kld::TextureCubeFace::NegativeZ,
		};
		for (const Kld::TextureCubeFace face : faces) {
			cube.updateCubeFace(face, Kld::TextureFormat::RGBA8U, 0, 0, 0, 1, 1, facePtr);
		}
		pass.environmentFallback_ = std::move(cube);
	}
	{
		auto blackArray = std::make_shared<std::array<std::uint8_t, 6u * 4u>>(
			std::array<std::uint8_t, 6u * 4u> {
				0u, 0u, 0u, 255u, 0u, 0u, 0u, 255u, 0u, 0u, 0u, 255u,
				0u, 0u, 0u, 255u, 0u, 0u, 0u, 255u, 0u, 0u, 0u, 255u,
			});
		const void* arrayPtr = blackArray->data();
		factory.retain(std::move(blackArray));
		pass.environmentArrayFallback_ = factory.createTexture2DArray(
			Kld::TextureFormat::RGBA8U, 1, 1, 6, arrayPtr);
	}
	pass.ltcTableData_ = std::make_shared<std::vector<glm::fvec4>>(Material::ltcTableTexels());
	pass.ltcTableBuffer_ = factory.createBuffer(
		static_cast<std::uint32_t>(sizeof(glm::fvec4) * pass.ltcTableData_->size()),
		Kld::BUFFER_USAGE_STORAGE, pass.ltcTableData_->data(), pass.ltcTableData_);
	return pass;
}

void DeferredPass::recordGeometry(std::span<const DeferredDraw> draws,
								  const Camera& camera,
								  bool clear)
{
	if (!isValid()) {
		throw std::logic_error("DeferredPass::recordGeometry: pass is invalid");
	}
	// Pre-create all uniform buffers BEFORE opening RenderPassScope.
	const FrameUniforms frame = frameUniformsOf(camera, Material::LightSet {});
	auto frameData = std::make_shared<FrameUniforms>(frame);
	const void* framePtr = frameData.get();
	factory_->retain(std::move(frameData));
	frameBuffer_ = std::make_shared<Buffer>(factory_->createBuffer(
		static_cast<std::uint32_t>(sizeof(FrameUniforms)),
		Kld::BUFFER_USAGE_UNIFORM, framePtr));

	struct DrawBindings {
		Kld::HandleId object = 0;
		Kld::HandleId surface = 0;
		Kld::HandleId morphUniforms = 0;
		Kld::HandleId graphMaterialUniforms = 0;
		Kld::HandleId graphFrameUniforms = 0;
		Kld::HandleId pipelineId = 0;
		bool isGraphMaterial = false;
		bool isMorph = false;
		bool isInstanced = false;
	};
	// Retain all per-draw Buffer handles on the pass until the next recordGeometry() call so
	// OpDestroyBuffer is not emitted before factory.submit() executes the recorded draws.
	lastGeometryBuffers_.clear();
	lastGeometryBuffers_.reserve(draws.size() * 4u);
	std::vector<DrawBindings> perDraw;
	perDraw.reserve(draws.size());
	const Kld::HandleId defaultPipelineId = gbufferPipeline_.id();
	const Kld::HandleId morphPipelineId = gbufferMorphPipeline_.id();
	const Kld::HandleId instancedPipelineId = gbufferInstancedPipeline_.id();
	const Kld::FrontFace frontFace =
		factory_->conventions().frontFace(Kld::FrontFace::CounterClockwise);
	for (const DeferredDraw& draw : draws) {
		auto objData = std::make_shared<ObjectUniforms>();
		objData->model = draw.model;
		objData->tint = draw.tint;
		const void* objPtr = objData.get();
		factory_->retain(std::move(objData));

		DrawBindings bindings;
		Buffer objectBuf = factory_->createBuffer(
			static_cast<std::uint32_t>(sizeof(ObjectUniforms)),
			Kld::BUFFER_USAGE_UNIFORM, objPtr);
		bindings.object = objectBuf.id();
		lastGeometryBuffers_.push_back(std::move(objectBuf));
		bindings.pipelineId = defaultPipelineId;

		if (draw.graphMaterial != nullptr) {
			const auto& compiledPtr = draw.graphMaterial->compiled;
			if (!compiledPtr || !compiledPtr->ok()) {
				throw std::logic_error(
					"DeferredPass::recordGeometry: DeferredDraw::graphMaterial is invalid");
			}
			if (compiledPtr->fragmentLayout.outputAttachmentCount != 4u) {
				throw std::logic_error(
					"DeferredPass::recordGeometry: graph material must use SurfaceOutput (4 MRTs)");
			}
			if (draw.pipelineCache == nullptr) {
				throw std::logic_error(
					"DeferredPass::recordGeometry: DeferredDraw::graphMaterial requires pipelineCache");
			}
			bindings.isGraphMaterial = true;
			bindings.pipelineId = draw.pipelineCache->acquire(
				*factory_, "LotteDeferredGraphMaterial", compiledPtr->pipeline,
				draw.graphMaterial->renderState, frontFace,
				compiledPtr->bindings.layout());

			if (compiledPtr->fragmentLayout.materialUniformBytes > 0u) {
				auto packed = std::make_shared<std::vector<glm::fvec4>>(
					draw.graphMaterial->packMaterialUniforms());
				const void* packedPtr = packed->data();
				factory_->retain(std::move(packed));
				Buffer matBuf = factory_->createBuffer(
					compiledPtr->fragmentLayout.materialUniformBytes,
					Kld::BUFFER_USAGE_UNIFORM, packedPtr);
				bindings.graphMaterialUniforms = matBuf.id();
				lastGeometryBuffers_.push_back(std::move(matBuf));
			}
			if (compiledPtr->fragmentLayout.usesFrameUniforms) {
				auto timeData = std::make_shared<glm::fvec4>(
					draw.graphMaterial->timeSeconds, 0.0f, 0.0f, 0.0f);
				const void* timePtr = timeData.get();
				factory_->retain(std::move(timeData));
				Buffer timeBuf = factory_->createBuffer(
					16u, Kld::BUFFER_USAGE_UNIFORM, timePtr);
				bindings.graphFrameUniforms = timeBuf.id();
				lastGeometryBuffers_.push_back(std::move(timeBuf));
			}
		} else {
			auto surfData = std::make_shared<DeferredSurfaceUniforms>(draw.surface);
			if (draw.normalTexture == 0) {
				surfData->mrEmissive.z = 0.0f;
			}
			const void* surfPtr = surfData.get();
			factory_->retain(std::move(surfData));
			Buffer surfBuf = factory_->createBuffer(
				static_cast<std::uint32_t>(sizeof(DeferredSurfaceUniforms)),
				Kld::BUFFER_USAGE_UNIFORM, surfPtr);
			bindings.surface = surfBuf.id();
			lastGeometryBuffers_.push_back(std::move(surfBuf));
			if (draw.customPipeline != nullptr) {
				if (draw.pipelineCache == nullptr) {
					throw std::logic_error(
						"DeferredPass::recordGeometry: DeferredDraw::customPipeline requires pipelineCache");
				}
				Material::RenderState state {};
				state.cull = draw.cull;
				bindings.pipelineId = draw.pipelineCache->acquire(
					*factory_, "LotteDeferredGBufferCustom", *draw.customPipeline, state,
					frontFace, &gbufferLayout_->binding);
			} else if (draw.morph != nullptr && draw.morph->isValid() && draw.morphSet != nullptr) {
				draw.morph->recordUpdateWeights(factory_->commands(), *draw.morphSet);
				auto morphData = std::make_shared<MorphUniforms>(
					draw.morph->uniforms(draw.morphVertexBase));
				const void* morphPtr = morphData.get();
				factory_->retain(std::move(morphData));
				Buffer morphBuf = factory_->createBuffer(
					static_cast<std::uint32_t>(sizeof(MorphUniforms)),
					Kld::BUFFER_USAGE_UNIFORM, morphPtr);
				bindings.morphUniforms = morphBuf.id();
				lastGeometryBuffers_.push_back(std::move(morphBuf));
				bindings.isMorph = true;
				bindings.pipelineId = morphPipelineId;
			} else if (draw.instanceBuffer != 0u && draw.instanceCount > 0u
				&& draw.range.instanceCount <= draw.instanceCount) {
				bindings.isInstanced = true;
				bindings.pipelineId = instancedPipelineId;
			}
		}
		perDraw.push_back(bindings);
	}

	RenderPassOptions options;
	options.clearColor = clear;
	options.clearDepth = clear;
	options.storeColor = true;
	options.storeDepth = true;
	CommandBuffer& commands = factory_->commands();
	RenderPassScope scope = gbuffer_.beginPass(commands, options);

	const ClipSpaceConventions& conv = camera.conventions();
	const PixelRect vp = conv.halRect(
		PixelRect { 0.0f, 0.0f, float(width_), float(height_) }, float(height_));
	KldOopDetail::setViewport(commands, vp.x, vp.y, vp.width, vp.height, 0.0f, 1.0f);
	KldOopDetail::setScissor(commands, static_cast<std::int32_t>(std::lround(vp.x)),
							 static_cast<std::int32_t>(std::lround(vp.y)),
							 static_cast<std::uint32_t>(std::max(vp.width, 0.0f)),
							 static_cast<std::uint32_t>(std::max(vp.height, 0.0f)));

	Kld::OpSetDepthStencilState depthState {};
	depthState.depthTestEnabled = true;
	depthState.depthWriteEnabled = true;
	depthState.depthCompare = Kld::CompareOp::LessOrEqual;
	KldOopDetail::setDepthStencilState(commands, depthState);

	Kld::OpSetBlendState blendState {};
	blendState.enabled = false;
	blendState.colorWriteMask = static_cast<std::uint8_t>(Kld::COLOR_WRITE_ALL);
	KldOopDetail::setBlendState(commands, blendState);

	Kld::HandleId activePipeline = defaultPipelineId;
	gbufferPipeline_.bind();
	materialSampler_.bind(1);
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 0u, frameBuffer_->id(), 0u,
			static_cast<std::uint32_t>(sizeof(FrameUniforms)) } } });

	bool lastWasGraph = false;
	for (std::size_t i = 0; i < draws.size(); ++i) {
		const DeferredDraw& draw = draws[i];
		if (perDraw[i].pipelineId != activePipeline) {
			commands.push({ Kld::Opcode::BindPipeline,
				{ .opBindPipeline = { perDraw[i].pipelineId } } });
			activePipeline = perDraw[i].pipelineId;
		}
		if (perDraw[i].isGraphMaterial) {
			const auto& compiled = *draw.graphMaterial->compiled;
			const auto& fragLayout = compiled.fragmentLayout;
			Kld::OpSetRasterizerState raster {};
			raster.cullMode = draw.graphMaterial->renderState.cull;
			raster.frontFace = frontFace;
			raster.polygonMode = Kld::PolygonMode::Fill;
			KldOopDetail::setRasterizerState(commands, raster);

			for (const auto& tex : fragLayout.textures) {
				const Kld::HandleId img =
					draw.graphMaterial->textureFor(tex.paramIndex, whiteFallback_.id());
				const Kld::HandleId smp =
					draw.graphMaterial->samplerFor(tex.paramIndex, materialSampler_.id());
				commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { tex.textureBinding, img,
						Kld::TextureBindingType::Texture2D } } });
				commands.push({ Kld::Opcode::BindSampler,
					{ .opBindSampler = { tex.samplerBinding, smp } } });
			}
			if (fragLayout.materialUniformBytes > 0u) {
				commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { fragLayout.materialUniformBinding,
						perDraw[i].graphMaterialUniforms, 0u,
						fragLayout.materialUniformBytes } } });
			}
			if (fragLayout.usesFrameUniforms) {
				commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { fragLayout.frameUniformBinding,
						perDraw[i].graphFrameUniforms, 0u, 16u } } });
			}
			commands.push({ Kld::Opcode::BindUniformBuffer,
				{ .opBindUniformBuffer = { 4u, perDraw[i].object, 0u,
					static_cast<std::uint32_t>(sizeof(ObjectUniforms)) } } });
			recordBind(commands, draw.mesh);
			recordDraw(commands, draw.mesh, draw.range);
			lastWasGraph = true;
			continue;
		}

		if (lastWasGraph) {
			materialSampler_.bind(1);
			lastWasGraph = false;
		}
		Kld::OpSetRasterizerState raster {};
		raster.cullMode = draw.cull;
		raster.frontFace = frontFace;
		raster.polygonMode = Kld::PolygonMode::Fill;
		KldOopDetail::setRasterizerState(commands, raster);

		const Kld::HandleId t1 = draw.baseColourTexture != 0 ? draw.baseColourTexture : whiteFallback_.id();
		const Kld::HandleId t2 = draw.metallicRoughnessTexture != 0 ? draw.metallicRoughnessTexture : whiteFallback_.id();
		const Kld::HandleId t3 = draw.normalTexture != 0 ? draw.normalTexture : flatNormalFallback_.id();
		const Kld::HandleId t4 = draw.occlusionTexture != 0 ? draw.occlusionTexture : whiteFallback_.id();
		const Kld::HandleId t5 = draw.emissiveTexture != 0 ? draw.emissiveTexture : whiteFallback_.id();
		commands.push({ Kld::Opcode::BindTexture, { .opBindTexture = { 1u, t1, Kld::TextureBindingType::Texture2D } } });
		commands.push({ Kld::Opcode::BindTexture, { .opBindTexture = { 2u, t2, Kld::TextureBindingType::Texture2D } } });
		commands.push({ Kld::Opcode::BindTexture, { .opBindTexture = { 3u, t3, Kld::TextureBindingType::Texture2D } } });
		commands.push({ Kld::Opcode::BindTexture, { .opBindTexture = { 4u, t4, Kld::TextureBindingType::Texture2D } } });
		commands.push({ Kld::Opcode::BindTexture, { .opBindTexture = { 5u, t5, Kld::TextureBindingType::Texture2D } } });

		commands.push({ Kld::Opcode::BindUniformBuffer,
			{ .opBindUniformBuffer = { 1u, perDraw[i].surface, 0u,
				static_cast<std::uint32_t>(sizeof(DeferredSurfaceUniforms)) } } });
		commands.push({ Kld::Opcode::BindUniformBuffer,
			{ .opBindUniformBuffer = { 4u, perDraw[i].object, 0u,
				static_cast<std::uint32_t>(sizeof(ObjectUniforms)) } } });
		if (perDraw[i].isMorph) {
			commands.push({ Kld::Opcode::BindUniformBuffer,
				{ .opBindUniformBuffer = { 5u, perDraw[i].morphUniforms, 0u,
					static_cast<std::uint32_t>(sizeof(MorphUniforms)) } } });
			if (draw.morph != nullptr && draw.morph->isValid()) {
				draw.morph->recordBind(commands, 6u);
			} else {
				commands.push({ Kld::Opcode::BindStorageBuffer,
					{ .opBindStorageBuffer = { 6u, morphFallback_.id(), 0u,
						static_cast<std::uint32_t>(sizeof(glm::fvec4)) } } });
			}
			recordBind(commands, draw.mesh);
			recordDraw(commands, draw.mesh, draw.range);
		} else if (perDraw[i].isInstanced) {
			const std::uint32_t instBytes = static_cast<std::uint32_t>(
				std::size_t(draw.instanceCount) * std::size_t(InstanceTexels) * sizeof(glm::fvec4));
			commands.push({ Kld::Opcode::BindStorageBuffer,
				{ .opBindStorageBuffer = { 1u, draw.instanceBuffer, 0u, instBytes } } });
			recordBind(commands, draw.mesh);
			recordDrawInstanced(commands, draw.mesh, draw.range);
		} else {
			recordBind(commands, draw.mesh);
			recordDraw(commands, draw.mesh, draw.range);
		}
	}
}

void DeferredPass::recordLighting(const DeferredLightingSettings& settings)
{
	if (!isValid()) {
		throw std::logic_error("DeferredPass::recordLighting: pass is invalid");
	}
	CommandBuffer& commands = factory_->commands();

	// Transition all 4 G-buffer colour attachments + depth to shader-read before compute.
	for (std::size_t idx = 0; idx < gbuffer_.colorAttachmentCount(); ++idx) {
		recordImageBarrier(commands, gbuffer_.colorImage(idx).id(),
			Kld::ResourceState::ColorAttachment, Kld::ResourceState::ShaderRead,
			Kld::PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT, Kld::PIPELINE_STAGE_COMPUTE_SHADER,
			Kld::ACCESS_COLOR_ATTACHMENT_WRITE, Kld::ACCESS_SHADER_READ);
	}
	if (gbuffer_.depthImage().id() != 0) {
		recordImageBarrier(commands, gbuffer_.depthImage().id(),
			Kld::ResourceState::DepthStencilAttachment, Kld::ResourceState::ShaderRead,
			Kld::PIPELINE_STAGE_LATE_FRAGMENT_TESTS, Kld::PIPELINE_STAGE_COMPUTE_SHADER,
			Kld::ACCESS_DEPTH_STENCIL_WRITE, Kld::ACCESS_SHADER_READ);
	}
	// Transition each unique non-zero shadow depth target to shader-read before sampling.
	const std::array<Kld::HandleId, 5> shadowHandles {
		settings.shadows.directionalMap0,
		settings.shadows.directionalMap1,
		settings.shadows.directionalMap2,
		settings.shadows.spotAtlas,
		settings.shadows.pointAtlas,
	};
	for (std::size_t idx = 0; idx < shadowHandles.size(); ++idx) {
		const Kld::HandleId handle = shadowHandles[idx];
		if (handle == 0)
			continue;
		bool duplicate = false;
		for (std::size_t prev = 0; prev < idx; ++prev) {
			if (shadowHandles[prev] == handle) {
				duplicate = true;
				break;
			}
		}
		if (duplicate)
			continue;
		recordImageBarrier(commands, handle,
			Kld::ResourceState::DepthStencilAttachment, Kld::ResourceState::ShaderRead,
			Kld::PIPELINE_STAGE_LATE_FRAGMENT_TESTS, Kld::PIPELINE_STAGE_COMPUTE_SHADER,
			Kld::ACCESS_DEPTH_STENCIL_WRITE, Kld::ACCESS_SHADER_READ);
	}

	const bool useClusters = (settings.clusterLists != nullptr
		&& settings.clusterGrid.clusterCount() > 0
		&& settings.clusterLists->maxLightsPerCluster() > 0);

	auto uniforms = std::make_shared<DeferredLightingUniforms>();
	uniforms->inverseViewProjection = glm::inverse(settings.camera.canonicalViewProjection());
	uniforms->cameraPosition = glm::fvec4(settings.camera.position(), 1.0f);
	const bool sunEnabled = glm::dot(settings.sun.directional.colour, settings.sun.directional.colour) > 0.0f;
	uniforms->lightDirection = glm::fvec4(settings.sun.directional.direction,
										  sunEnabled ? 1.0f : 0.0f);
	uniforms->lightColour = glm::fvec4(settings.sun.directional.colour, 1.0f);
	uniforms->ambient = glm::fvec4(settings.sun.ambient, settings.shadows.ambientShadowStrength);
	const bool yUp = (settings.camera.conventions().yAxis() == Kld::ClipSpaceYAxis::Up);
	// inverseViewProjection is built from canonicalViewProjection(), which always uses [0, 1] depth.
	uniforms->viewportInfo = glm::fvec4(float(width_), float(height_),
										yUp ? 1.0f : 0.0f, 1.0f);
	uniforms->clusterGrid = useClusters
		? glm::uvec4(settings.clusterGrid.x, settings.clusterGrid.y, settings.clusterGrid.z,
					 settings.clusterLists->maxLightsPerCluster())
		: glm::uvec4(0u, 0u, 0u, 0u);
	uniforms->clusterSliceDepth = glm::fvec4(
		settings.clusterGrid.nearPlane,
		settings.clusterGrid.farPlane,
		settings.clusterGrid.slices == ClusterSliceDistribution::Logarithmic ? 1.0f : 0.0f,
		static_cast<float>(settings.punctualLights.size()));
	uniforms->clearColour = glm::fvec4(settings.clearColor, 1.0f);
	uniforms->environmentParameters = settings.environment.environmentParameters;
	const bool renderSky = settings.environment.renderSkybox
		&& (settings.environment.environmentCube != 0);
	uniforms->skyParameters = glm::fvec4(renderSky ? 1.0f : 0.0f,
										 settings.environment.skyboxIntensity,
										 0.0f, 0.0f);
	uniforms->fogParameters = settings.environment.fogParameters;
	const void* uPtr = uniforms.get();
	factory_->retain(std::move(uniforms));
	lightingUniformBuffer_ = std::make_shared<Buffer>(factory_->createBuffer(
		static_cast<std::uint32_t>(sizeof(DeferredLightingUniforms)),
		Kld::BUFFER_USAGE_UNIFORM, uPtr));

	auto shadowUniforms = std::make_shared<DeferredShadowUniforms>(settings.shadows.uniforms);
	const void* suPtr = shadowUniforms.get();
	factory_->retain(std::move(shadowUniforms));
	shadowUniformBuffer_ = std::make_shared<Buffer>(factory_->createBuffer(
		static_cast<std::uint32_t>(sizeof(DeferredShadowUniforms)),
		Kld::BUFFER_USAGE_UNIFORM, suPtr));

	auto areaUniforms = std::make_shared<DeferredAreaLightUniforms>(settings.areaLights);
	const void* auPtr = areaUniforms.get();
	factory_->retain(std::move(areaUniforms));
	areaLightUniformBuffer_ = std::make_shared<Buffer>(factory_->createBuffer(
		static_cast<std::uint32_t>(sizeof(DeferredAreaLightUniforms)),
		Kld::BUFFER_USAGE_UNIFORM, auPtr));

	auto lightsVec = std::make_shared<std::vector<GpuPunctualLight>>();
	if (settings.punctualLights.empty()) {
		lightsVec->push_back(GpuPunctualLight {});
	} else {
		lightsVec->reserve(settings.punctualLights.size());
		for (const Material::PunctualLight& light : settings.punctualLights) {
			lightsVec->push_back(packPunctualLight(light));
		}
	}
	const std::uint32_t lightsBytes = static_cast<std::uint32_t>(lightsVec->size() * sizeof(GpuPunctualLight));
	const void* lightsPtr = lightsVec->data();
	factory_->retain(std::move(lightsVec));
	punctualBuffer_ = std::make_shared<Buffer>(factory_->createBuffer(
		lightsBytes, Kld::BUFFER_USAGE_STORAGE, lightsPtr));

	auto countsVec = std::make_shared<std::vector<std::uint32_t>>();
	auto indicesVec = std::make_shared<std::vector<std::uint32_t>>();
	if (useClusters) {
		const std::size_t cellCount = settings.clusterLists->clusterCount();
		const std::uint32_t cap = settings.clusterLists->maxLightsPerCluster();
		countsVec->resize(cellCount, 0u);
		indicesVec->resize(cellCount * std::size_t(cap), 0u);
		for (std::size_t cell = 0; cell < cellCount; ++cell) {
			const std::span<const std::uint32_t> cellLights = settings.clusterLists->lights(cell);
			(*countsVec)[cell] = static_cast<std::uint32_t>(cellLights.size());
			const std::size_t base = cell * std::size_t(cap);
			for (std::size_t i = 0; i < cellLights.size(); ++i) {
				(*indicesVec)[base + i] = cellLights[i];
			}
		}
	}
	if (countsVec->empty()) countsVec->push_back(0u);
	if (indicesVec->empty()) indicesVec->push_back(0u);
	const std::uint32_t countsBytes = static_cast<std::uint32_t>(countsVec->size() * sizeof(std::uint32_t));
	const std::uint32_t indicesBytes = static_cast<std::uint32_t>(indicesVec->size() * sizeof(std::uint32_t));
	const void* countsPtr = countsVec->data();
	const void* indicesPtr = indicesVec->data();
	factory_->retain(std::move(countsVec));
	factory_->retain(std::move(indicesVec));
	clusterCountBuffer_ = std::make_shared<Buffer>(factory_->createBuffer(
		countsBytes, Kld::BUFFER_USAGE_STORAGE, countsPtr));
	clusterIndexBuffer_ = std::make_shared<Buffer>(factory_->createBuffer(
		indicesBytes, Kld::BUFFER_USAGE_STORAGE, indicesPtr));

	lightingPipeline_.bind();
	linearSampler_.bind(0);
	shadowSampler_.bind(1);
	environmentSampler_.bind(2);
	const Kld::HandleId fallbackDepth = shadowFallback_.id();
	const Kld::HandleId envCube = settings.environment.environmentCube != 0
		? settings.environment.environmentCube : environmentFallback_.id();
	const Kld::HandleId irrArray = settings.environment.irradianceCube != 0
		? settings.environment.irradianceCube : environmentArrayFallback_.id();
	const Kld::HandleId prefArray = settings.environment.prefilteredCube != 0
		? settings.environment.prefilteredCube : environmentArrayFallback_.id();
	const Kld::HandleId brdfLut = settings.environment.brdfLut != 0
		? settings.environment.brdfLut : blackFallback_.id();
	commands.push({ Kld::Opcode::BindTexture, { .opBindTexture = { 0u, gbuffer_.colorImage(0).id(), Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture, { .opBindTexture = { 1u, gbuffer_.colorImage(1).id(), Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture, { .opBindTexture = { 2u, gbuffer_.colorImage(2).id(), Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture, { .opBindTexture = { 3u, gbuffer_.colorImage(3).id(), Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture, { .opBindTexture = { 4u, gbuffer_.depthImage().id(), Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture, { .opBindTexture = { 5u, settings.shadows.directionalMap0 != 0 ? settings.shadows.directionalMap0 : fallbackDepth, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture, { .opBindTexture = { 6u, settings.shadows.directionalMap1 != 0 ? settings.shadows.directionalMap1 : fallbackDepth, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture, { .opBindTexture = { 7u, settings.shadows.directionalMap2 != 0 ? settings.shadows.directionalMap2 : fallbackDepth, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture, { .opBindTexture = { 8u, settings.shadows.spotAtlas != 0 ? settings.shadows.spotAtlas : fallbackDepth, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture, { .opBindTexture = { 9u, settings.shadows.pointAtlas != 0 ? settings.shadows.pointAtlas : fallbackDepth, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture, { .opBindTexture = { 10u, envCube, Kld::TextureBindingType::TextureCube } } });
	commands.push({ Kld::Opcode::BindTexture, { .opBindTexture = { 11u, irrArray, Kld::TextureBindingType::ArrayTexture2D } } });
	commands.push({ Kld::Opcode::BindTexture, { .opBindTexture = { 12u, prefArray, Kld::TextureBindingType::ArrayTexture2D } } });
	commands.push({ Kld::Opcode::BindTexture, { .opBindTexture = { 13u, brdfLut, Kld::TextureBindingType::Texture2D } } });

	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 0u, lightingUniformBuffer_->id(), 0u,
			static_cast<std::uint32_t>(sizeof(DeferredLightingUniforms)) } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 1u, shadowUniformBuffer_->id(), 0u,
			static_cast<std::uint32_t>(sizeof(DeferredShadowUniforms)) } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 2u, areaLightUniformBuffer_->id(), 0u,
			static_cast<std::uint32_t>(sizeof(DeferredAreaLightUniforms)) } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 0u, punctualBuffer_->id(), 0u, lightsBytes } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 1u, clusterCountBuffer_->id(), 0u, countsBytes } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 2u, clusterIndexBuffer_->id(), 0u, indicesBytes } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 3u, ltcTableBuffer_.id(), 0u,
			static_cast<std::uint32_t>(sizeof(glm::fvec4) * ltcTableData_->size()) } } });
	litTarget_.bindStorage(commands, 0, Kld::StorageAccess::WriteOnly, 0);
	litTarget_.bindStorage(commands, 1, Kld::StorageAccess::WriteOnly, 2);

	const std::uint32_t groupsX = (std::uint32_t(width_) + 7u) / 8u;
	const std::uint32_t groupsY = (std::uint32_t(height_) + 7u) / 8u;
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { groupsX, groupsY, 1u } } });

	recordImageBarrier(commands, litImageHandle(),
		Kld::ResourceState::ShaderWrite, Kld::ResourceState::ShaderRead,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER,
		Kld::PIPELINE_STAGE_FRAGMENT_SHADER | Kld::PIPELINE_STAGE_COMPUTE_SHADER,
		Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);
	recordImageBarrier(commands, ambientImageHandle(),
		Kld::ResourceState::ShaderWrite, Kld::ResourceState::ShaderRead,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER,
		Kld::PIPELINE_STAGE_FRAGMENT_SHADER | Kld::PIPELINE_STAGE_COMPUTE_SHADER,
		Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);
}

void DeferredPass::recordPrepareForwardOverlay()
{
	if (!isValid()) {
		throw std::logic_error("DeferredPass::recordPrepareForwardOverlay: pass is invalid");
	}
	CommandBuffer& commands = factory_->commands();
	recordImageBarrier(commands, litImageHandle(),
		Kld::ResourceState::ShaderRead, Kld::ResourceState::ColorAttachment,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER, Kld::PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT,
		Kld::ACCESS_SHADER_READ, Kld::ACCESS_COLOR_ATTACHMENT_WRITE);
	recordImageBarrier(commands, normalImageHandle(),
		Kld::ResourceState::ShaderRead, Kld::ResourceState::ColorAttachment,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER, Kld::PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT,
		Kld::ACCESS_SHADER_READ, Kld::ACCESS_COLOR_ATTACHMENT_WRITE);
	recordImageBarrier(commands, ambientImageHandle(),
		Kld::ResourceState::ShaderRead, Kld::ResourceState::ColorAttachment,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER, Kld::PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT,
		Kld::ACCESS_SHADER_READ, Kld::ACCESS_COLOR_ATTACHMENT_WRITE);
	if (depthImageHandle() != 0) {
		recordImageBarrier(commands, depthImageHandle(),
			Kld::ResourceState::ShaderRead, Kld::ResourceState::DepthStencilAttachment,
			Kld::PIPELINE_STAGE_COMPUTE_SHADER,
			Kld::PIPELINE_STAGE_EARLY_FRAGMENT_TESTS | Kld::PIPELINE_STAGE_LATE_FRAGMENT_TESTS,
			Kld::ACCESS_SHADER_READ,
			Kld::ACCESS_DEPTH_STENCIL_READ | Kld::ACCESS_DEPTH_STENCIL_WRITE);
	}
}

void DeferredPass::recordPreparePostResolve()
{
	if (!isValid()) {
		throw std::logic_error("DeferredPass::recordPreparePostResolve: pass is invalid");
	}
	CommandBuffer& commands = factory_->commands();
	recordImageBarrier(commands, litImageHandle(),
		Kld::ResourceState::ColorAttachment, Kld::ResourceState::ShaderRead,
		Kld::PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
		Kld::ACCESS_COLOR_ATTACHMENT_WRITE, Kld::ACCESS_SHADER_READ);
	recordImageBarrier(commands, normalImageHandle(),
		Kld::ResourceState::ColorAttachment, Kld::ResourceState::ShaderRead,
		Kld::PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
		Kld::ACCESS_COLOR_ATTACHMENT_WRITE, Kld::ACCESS_SHADER_READ);
	recordImageBarrier(commands, ambientImageHandle(),
		Kld::ResourceState::ColorAttachment, Kld::ResourceState::ShaderRead,
		Kld::PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
		Kld::ACCESS_COLOR_ATTACHMENT_WRITE, Kld::ACCESS_SHADER_READ);
	if (depthImageHandle() != 0) {
		recordImageBarrier(commands, depthImageHandle(),
			Kld::ResourceState::DepthStencilAttachment, Kld::ResourceState::ShaderRead,
			Kld::PIPELINE_STAGE_LATE_FRAGMENT_TESTS,
			Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
			Kld::ACCESS_DEPTH_STENCIL_WRITE, Kld::ACCESS_SHADER_READ);
	}
}

void DeferredPass::recordWithWboit(std::span<const DeferredDraw> opaqueDraws,
								   const DeferredLightingSettings& settings,
								   WboitPass& wboit,
								   std::span<const WboitEmitDraw> transparentDraws,
								   bool clearGBuffer)
{
	recordGeometry(opaqueDraws, settings.camera, clearGBuffer);
	recordLighting(settings);
	const FrameUniforms frame = frameUniformsOf(settings.camera, settings.sun);
	wboit.recordEmit(frame, transparentDraws);
	wboit.record(litImageHandle());
}

} // namespace Gfx
} // namespace Lotte
