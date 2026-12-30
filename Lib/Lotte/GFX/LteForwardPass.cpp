#include <Lotte/GFX/LteForwardPass.hpp>
#include <Lotte/GFX/LteGraphMaterial.hpp>
#include <Lotte/GFX/LtePortalConsumer.hpp>
#include <Lotte/Material/LteLtc.hpp>
#include <Lotte/Material/LteSphericalHarmonics.hpp>
#include <Lotte/GFX/LtePipelineCache.hpp>
#include <array>
#include <cmath>
#include <cstring>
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
		left.lightViewProjection == right.lightViewProjection &&
		left.lightViewProjection1 == right.lightViewProjection1 &&
		left.lightViewProjection2 == right.lightViewProjection2 &&
		left.lightDirection == right.lightDirection &&
		left.lightColour == right.lightColour && left.ambient == right.ambient &&
		left.cameraPosition == right.cameraPosition &&
		left.shadowParameters == right.shadowParameters &&
		left.shadowCascadeSplits == right.shadowCascadeSplits &&
		left.spotViewProjection == right.spotViewProjection &&
		left.spotShadowParameters == right.spotShadowParameters &&
		left.fogParameters == right.fogParameters &&
		left.environmentParameters == right.environmentParameters &&
		left.pointViewProjection == right.pointViewProjection &&
		left.pointShadowParameters == right.pointShadowParameters &&
		left.alphaTestParameters == right.alphaTestParameters &&
		left.worldOrigin == right.worldOrigin &&
		left.probeBoundsMin == right.probeBoundsMin &&
		left.probeBoundsMax == right.probeBoundsMax &&
		left.probeCounts == right.probeCounts &&
		left.shadowAtlas == right.shadowAtlas &&
		left.shadowQuality == right.shadowQuality &&
		left.shadowFilterParameters == right.shadowFilterParameters &&
		left.spotShadowArrayParameters == right.spotShadowArrayParameters &&
		left.spotShadowViewProjections == right.spotShadowViewProjections &&
		left.pointShadowArrayParameters == right.pointShadowArrayParameters &&
		left.pointShadowViewProjections == right.pointShadowViewProjections;
}

/// @brief True when two surface blocks carry the same values.
bool sameSurface(const Material::SurfaceConstants& left,
				 const Material::SurfaceConstants& right) noexcept
{
	return left.baseColour == right.baseColour && left.flags == right.flags &&
		   left.surfaceParameters == right.surfaceParameters && left.emissive == right.emissive;
}

bool sameMaterialSurface(const MaterialSurfaceUniforms& left,
					const MaterialSurfaceUniforms& right) noexcept
{
	if (!(left.clearcoat == right.clearcoat && left.sheen == right.sheen &&
		  left.transmission == right.transmission && left.attenuation == right.attenuation &&
		  left.iridescence == right.iridescence && left.anisotropy == right.anisotropy &&
		  left.specular == right.specular && left.surface == right.surface &&
		  left.scatter == right.scatter && left.features == right.features &&
		  left.detail == right.detail && left.macro == right.macro && left.portal == right.portal)) {
		return false;
	}
	for (std::size_t slot = 0; slot < Material::MaterialUniformSlotCount; ++slot) {
		if (!(left.uvRow0[slot] == right.uvRow0[slot]
			  && left.uvRow1[slot] == right.uvRow1[slot]))
			return false;
	}
	return true;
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
	std::array<Kld::UniformBufferBindingLayout, 7> uniformBuffers { {
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(FrameUniforms)),
										  Kld::ShaderStage::Vertex },
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(FrameUniforms)),
										  Kld::ShaderStage::Fragment },
		Kld::UniformBufferBindingLayout {
			1, static_cast<std::uint32_t>(sizeof(Material::SurfaceConstants)),
			Kld::ShaderStage::Fragment },
		Kld::UniformBufferBindingLayout { 2, static_cast<std::uint32_t>(sizeof(PunctualLightBlock)),
										  Kld::ShaderStage::Fragment },
		Kld::UniformBufferBindingLayout { 3, static_cast<std::uint32_t>(sizeof(MaterialSurfaceUniforms)),
										  Kld::ShaderStage::Fragment },
		Kld::UniformBufferBindingLayout { 4, static_cast<std::uint32_t>(sizeof(ObjectUniforms)),
										  Kld::ShaderStage::Vertex },
		Kld::UniformBufferBindingLayout { 5, static_cast<std::uint32_t>(sizeof(MorphUniforms)),
										  Kld::ShaderStage::Vertex },
	} };
	/**
	 * @brief The shadow map's texture unit and its sampler, both read by the fragment stage.
	 *
	 * One row each: the fragment module declares `Texture2D` at `[[vk::binding(0, 0)]]` and its
	 * `SamplerState` at `[[vk::binding(0, 1)]]`, which is exactly the "*slot* in set 0 / set 1"
	 * mapping Kaldi's backend documents. The texture is declared even when no map is bound, because
	 * a declarative layout cannot be conditional per frame - `shadowParameters.x` gates the fetch.
	 */
	/** @brief The 32 fragment rows below plus, last, the optional vertex-stage palette texture. */
	std::array<Kld::SampledTextureBindingLayout, ForwardPassSampledTextureSlotCount + 1>
		sampledTextures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
										   Kld::ShaderStage::Fragment },
		// The material texture slots (`[[vk::binding(1, 0)]]` ... `(5, 0)`). Every slot is
		// declared whether or not a material uses it: the pass binds neutral fallbacks, so the
		// shader has one path instead of a permutation per map combination.
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1,
										   Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 2, Kld::TextureBindingType::Texture2D, 1,
										   Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 3, Kld::TextureBindingType::Texture2D, 1,
										   Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 4, Kld::TextureBindingType::Texture2D, 1,
										   Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 5, Kld::TextureBindingType::Texture2D, 1,
										   Kld::ShaderStage::Fragment },
		// The CPU-built cluster map: four packed light indices and a count per texel.
		Kld::SampledTextureBindingLayout { 6, Kld::TextureBindingType::Texture2D, 1,
										   Kld::ShaderStage::Fragment },
		// Cascade 1 and 2 depth images; cascade 0 uses slot 0 above.
		Kld::SampledTextureBindingLayout { 7, Kld::TextureBindingType::Texture2D, 1,
										   Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 8, Kld::TextureBindingType::Texture2D, 1,
										   Kld::ShaderStage::Fragment },
		// First spot light's depth image.
		Kld::SampledTextureBindingLayout { 9, Kld::TextureBindingType::Texture2D, 1,
										   Kld::ShaderStage::Fragment },
		// Environment cubemap for sky IBL.
		Kld::SampledTextureBindingLayout { 10, Kld::TextureBindingType::TextureCube, 1,
										   Kld::ShaderStage::Fragment },
		// The point-light face maps, packed into one multi-light 6x4 atlas (`pointShadowAtlas`, the
		// `Gfx::PointShadowArrayColumns` x `Gfx::PointShadowArrayRows` tile grid). Separate
		// bindings pushed the module over the 32-sampler fragment-stage ceiling every GL profile
		// enforces; the atlas leaves the pass at `ForwardPassSampledTextureSlotCount` samplers.
		Kld::SampledTextureBindingLayout { 11, Kld::TextureBindingType::Texture2D, 1,
										   Kld::ShaderStage::Fragment },
		// Precomputed IBL (`IblPrefilterPass` / `Material::CubemapEnvironment`): irradiance array,
		// prefiltered array, BRDF LUT. `environmentParameters.x > 1.5` selects the set; the
		// sky-cube approximation stays at slot 10 for `x == 1`.
		Kld::SampledTextureBindingLayout { 12, Kld::TextureBindingType::ArrayTexture2D, 1,
										   Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 13, Kld::TextureBindingType::ArrayTexture2D, 1,
										   Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 14, Kld::TextureBindingType::Texture2D, 1,
										   Kld::ShaderStage::Fragment },
		// Named extension texture slots: one binding per TextureSlot beyond the core five.
		Kld::SampledTextureBindingLayout { 17, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 18, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 19, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 20, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 21, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 22, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 23, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 24, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 25, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 26, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 27, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 28, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 29, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		// The detail layer's multiplier (`[[vk::binding(30, 0)]]`), sampled with `materialSampler`.
		Kld::SampledTextureBindingLayout { 30, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 31, Kld::TextureBindingType::Texture2D, 1,
									   Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 32, Kld::TextureBindingType::Texture2D, 1,
									   Kld::ShaderStage::Fragment },
		// The height field for the parallax offset (`[[vk::binding(33, 0)]]`); a 1x1 black fallback
		// reads zero and leaves the base uv untouched.
		Kld::SampledTextureBindingLayout { 33, Kld::TextureBindingType::Texture2D, 1,
									   Kld::ShaderStage::Fragment },
		// The palette texture fallback (`[[vk::binding(15, 0)]]` in `skin_common.hlsl`): declared
		// only by a pass created with `SkinPaletteBinding::Texture`, and only in the vertex
		// stage. Slot 15 is free in the fragment table above and is the last unit a vertex
		// stage is guaranteed on GL.
		Kld::SampledTextureBindingLayout { SkinPaletteTextureSlot,
									   Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Vertex },
	} };
	static_assert(ForwardPassSampledTextureSlotCount <= ForwardPassSampledTextureSlotLimit,
		      "the forward shader cannot declare more sampled textures than a GL fragment "
		      "stage has sampler units");
	static_assert(ForwardPassSamplerSlotLimit == 16,
		"the forward shader declares exactly the 16 sampler slots D3D11/12 allow per stage");
	std::array<Kld::SamplerBindingLayout, ForwardPassSamplerSlotLimit> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Fragment },
		Kld::SamplerBindingLayout { 1, 1, Kld::ShaderStage::Fragment },
		Kld::SamplerBindingLayout { 2, 1, Kld::ShaderStage::Fragment },
		Kld::SamplerBindingLayout { 3, 1, Kld::ShaderStage::Fragment },
		Kld::SamplerBindingLayout { 4, 1, Kld::ShaderStage::Fragment },
		Kld::SamplerBindingLayout { 5, 1, Kld::ShaderStage::Fragment },
		Kld::SamplerBindingLayout { 6, 1, Kld::ShaderStage::Fragment },
		Kld::SamplerBindingLayout { 7, 1, Kld::ShaderStage::Fragment },
		Kld::SamplerBindingLayout { 8, 1, Kld::ShaderStage::Fragment },
		Kld::SamplerBindingLayout { 9, 1, Kld::ShaderStage::Fragment },
		Kld::SamplerBindingLayout { 10, 1, Kld::ShaderStage::Fragment },
		Kld::SamplerBindingLayout { 11, 1, Kld::ShaderStage::Fragment },
		Kld::SamplerBindingLayout { 12, 1, Kld::ShaderStage::Fragment },
		Kld::SamplerBindingLayout { 13, 1, Kld::ShaderStage::Fragment },
		Kld::SamplerBindingLayout { 14, 1, Kld::ShaderStage::Fragment },
		Kld::SamplerBindingLayout { 15, 1, Kld::ShaderStage::Fragment },
	} };
	/**
	 * @brief The optional joint-palette storage block: one `mat4` per joint, read by the vertex
	 * stage at slot 0 of set 3.
	 *
	 * The declared range is one matrix, the smallest contract a backend can build a descriptor
	 * from; the actual bind uses the uploaded palette's full byte size.
	 */
	/**
	 * @brief The declared storage blocks: the optional joint palette at slot 0, the per-instance
	 * records at slot 1, and the GPU cluster counts/indices at slots 2 and 4.
	 *
	 * The cluster descriptors are always declared so one pipeline serves both the CPU-map and the
	 * compute-list paths. A non-skinned pass binds a 1-word palette fallback at slot 0 and a
	 * non-instanced pass an identity record fallback at slot 1, which costs one descriptor each
	 * and no branch in the shader.
	 */
	std::array<Kld::StorageBufferBindingLayout, 9> storageBuffers { {
		Kld::StorageBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(glm::mat4)),
										  Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Vertex },
		// The per-instance records (`Gfx::instanceTexels`): `InstanceTexels` `float4`s per record,
		// read by the vertex stage at `SV_InstanceID` (`lambert_instanced.vert.hlsl`).
		Kld::StorageBufferBindingLayout { 1,
			static_cast<std::uint32_t>(sizeof(glm::fvec4) * InstanceTexels
									   * ForwardPassInstanceLimit),
			Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Vertex },
		Kld::StorageBufferBindingLayout { 2,
			static_cast<std::uint32_t>(sizeof(std::uint32_t) * 16u * 8u * 24u),
			Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Fragment },
		// The LTC area-light table (`Material::ltcTableTexels`): two `float4` texels per
		// 64 x 64 cell, read by the fragment stage through `ltc_quad.hlsl` (`lambert.frag`).
		Kld::StorageBufferBindingLayout { 3,
			static_cast<std::uint32_t>(sizeof(glm::fvec4) * Material::LtcTable::Size
						   * Material::LtcTable::Size * 2u),
			Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Fragment },
		Kld::StorageBufferBindingLayout { 4,
			static_cast<std::uint32_t>(sizeof(std::uint32_t) * 16u * 8u * 24u
						   * MaxPunctualLights),
			Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Fragment },
		// The probe grid (`ProbeUpdatePass::probeBuffer()`): `ShProbeFloat4s` `float4`s per probe
		// (its L2 spherical-harmonic irradiance), `ForwardPassProbeLimit` probes.
		Kld::StorageBufferBindingLayout { 5,
			static_cast<std::uint32_t>(sizeof(glm::fvec4) * ForwardPassProbeLimit * Lotte::Material::ShProbeFloat4s),
			Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Fragment },
		// Morph target texels (`UploadedMorphTargets`): vertex stage, only in morph pipelines.
		Kld::StorageBufferBindingLayout { 6,
			static_cast<std::uint32_t>(sizeof(glm::fvec4)),
			Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Vertex },
		// The radiance-cascade read-out (`setCascadeBuffer`, `radiance_cascade.hlsl`): the ladder
		// descriptor at slot 7 and the packed intervals at slot 8, fragment stage.
		Kld::StorageBufferBindingLayout { 7,
			static_cast<std::uint32_t>(sizeof(glm::fvec4) * 3u
						   * (ForwardPassCascadeMaxLevels + 1u)),
			Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Fragment },
		Kld::StorageBufferBindingLayout { 8,
			static_cast<std::uint32_t>(sizeof(glm::fvec4)),
			Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Fragment },
	} };
	/// @brief The layout the pipeline is created with.
	Kld::PipelineBindingLayout binding {};
};

MaterialSurfaceUniforms materialSurfaceUniforms(
	const Material::MaterialDescription& material) noexcept
{
	MaterialSurfaceUniforms values;
	values.clearcoat = glm::fvec4(material.clearcoatFactor, material.clearcoatRoughness,
								  material.clearcoatNormalScale, 0.0f);
	values.sheen = glm::fvec4(material.sheenColourFactor, material.sheenRoughness);
	values.transmission = glm::fvec4(material.transmissionFactor, material.thicknessFactor,
									 material.attenuationDistance, material.iridescenceFactor);
	values.attenuation = glm::fvec4(material.attenuationColour, 0.0f);
	values.iridescence = glm::fvec4(material.iridescenceIor,
									material.iridescenceThicknessMinimum,
									material.iridescenceThicknessMaximum, 0.0f);
	values.anisotropy = glm::fvec4(material.anisotropyStrength, material.anisotropyRotation,
								   0.0f, 0.0f);
	values.specular = glm::fvec4(material.specularFactor, material.specularColourFactor);
	// `surface.z` packs shader flags (`lambert.frag`):
	//   bit 0 (1):    `RefractionType::Thin` shell
	//   bit 1 (2):    `RefractionMode::Cubemap` environment tier (§5.6)
	//   bit 2 (4):    `DetailNormalBlend::Reoriented` detail normal (§5.1 - clear is UDN)
	//   bit 3 (8):    bound normal/bump map
	//   bit 4 (16):   bound height map
	//   bit 5 (32):   bound specular factor texture
	//   bit 6 (64):   bound specular colour texture
	//   bit 7 (128):  bound metallic-roughness texture
	//   bit 8 (256):  non-identity UV transform or UV1 selection on any slot
	//   bit 9 (512):  Screen-Space Displacement active
	//   bit 10 (1024): flags populated by ForwardPass (clear -> conservative legacy sampling)
	const bool hasNormalMap =
		material.textures[static_cast<std::size_t>(Material::TextureSlot::Normal)].isBound()
		|| material.detail.normalStrength > 0.0f;
	const bool hasHeightMap =
		material.textures[static_cast<std::size_t>(Material::TextureSlot::HeightMap)].isBound()
		|| material.heightScale > 0.0f;
	const bool hasSpecularMap =
		material.textures[static_cast<std::size_t>(Material::TextureSlot::Specular)].isBound();
	const bool hasSpecularColourMap =
		material.textures[static_cast<std::size_t>(Material::TextureSlot::SpecularColour)].isBound();
	const bool hasMetallicRoughnessMap =
		material.textures[static_cast<std::size_t>(Material::TextureSlot::MetallicRoughness)].isBound();
	const std::uint32_t shaderFlags =
		(material.refractionType == Material::RefractionType::Thin ? 1u : 0u)
		| (material.refractionMode == Material::RefractionMode::Cubemap ? 2u : 0u)
		| (material.detail.normalBlend == Material::DetailNormalBlend::Reoriented ? 4u : 0u)
		| (hasNormalMap ? 8u : 0u)
		| (hasHeightMap ? 16u : 0u)
		| (hasSpecularMap ? 32u : 0u)
		| (hasSpecularColourMap ? 64u : 0u)
		| (hasMetallicRoughnessMap ? 128u : 0u)
		| 1024u;
	values.surface = glm::fvec4(material.ior, material.dispersion, float(shaderFlags),
		material.heightScale);
	values.scatter = glm::fvec4(material.multiscatterColourFactor, material.scatterStrength);
	values.features = glm::uvec4(material.features(), 0u, 0u, 0u);
	values.detail = glm::fvec4(material.detail.strength, material.detail.scale,
		static_cast<float>(material.detail.quality),
		std::clamp(material.detail.normalStrength, 0.0f, 1.0f));
	values.macro = glm::fvec4(material.macro.strength, material.macro.scale, 0.0f, 0.0f);
	const bool portalSurface = Material::hasSurfaceFlag(material.surfaceFlags,
													  Material::SurfaceFlag::Mirror)
		|| Material::hasSurfaceFlag(material.surfaceFlags, Material::SurfaceFlag::Portal);
	values.portal = glm::fvec4(portalSurface ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
	values.parallax = glm::fvec4(material.parallaxSilhouetteClip ? 1.0f : 0.0f,
		material.parallaxCurvedHorizon ? 1.0f : 0.0f,
		std::clamp(material.parallaxSelfShadow, 0.0f, 1.0f),
		float(std::clamp<std::uint32_t>(material.parallaxSteps, 1u, 64u)));
	values.curvature = glm::fvec4(material.parallaxCurvature, 0.0f, 0.0f);
	for (std::size_t slot = 0; slot < Material::MaterialUniformSlotCount; ++slot) {
		const Material::TextureBinding& binding = material.textures[slot];
		float scaleX = 1.0f;
		float scaleY = 1.0f;
		float offsetX = 0.0f;
		float offsetY = 0.0f;
		float cosine = 1.0f;
		float sine = 0.0f;
		if (binding.transform.enabled) {
			scaleX = binding.transform.scale.x;
			scaleY = binding.transform.scale.y;
			offsetX = binding.transform.offset.x;
			offsetY = binding.transform.offset.y;
			cosine = std::cos(binding.transform.rotation);
			sine = std::sin(binding.transform.rotation);
		}
		values.uvRow0[slot] = glm::fvec4(cosine * scaleX, -sine * scaleY, offsetX,
			float(binding.texCoord));
		values.uvRow1[slot] = glm::fvec4(sine * scaleX, cosine * scaleY, offsetY, 0.0f);
	}
	return values;
}

std::uint32_t forwardSamplerSlotFor(Material::TextureSlot slot) noexcept
{
	switch (slot) {
	case Material::TextureSlot::BaseColour: return 1u;
	case Material::TextureSlot::MetallicRoughness: return 2u;
	case Material::TextureSlot::Normal: return 3u;
	case Material::TextureSlot::Occlusion: return 4u;
	case Material::TextureSlot::Emissive: return 5u;
	case Material::TextureSlot::Clearcoat:
	case Material::TextureSlot::ClearcoatRoughness:
	case Material::TextureSlot::ClearcoatNormal: return 7u;
	case Material::TextureSlot::SheenColour:
	case Material::TextureSlot::SheenRoughness: return 8u;
	case Material::TextureSlot::Transmission:
	case Material::TextureSlot::Thickness: return 9u;
	case Material::TextureSlot::Iridescence:
	case Material::TextureSlot::IridescenceThickness: return 10u;
	case Material::TextureSlot::Anisotropy:
	case Material::TextureSlot::MultiscatterColour: return 11u;
	case Material::TextureSlot::Specular:
	case Material::TextureSlot::SpecularColour: return 12u;
	case Material::TextureSlot::Detail:
	case Material::TextureSlot::DetailNormal: return 13u;
	case Material::TextureSlot::Macro: return 14u;
	case Material::TextureSlot::HeightMap: return 15u;
	default: return 0u;
	}
}

MaterialSamplerDescriptions materialSamplerDescriptions(
	const Material::MaterialDescription& material) noexcept
{
	MaterialSamplerDescriptions result;
	std::array<bool, ForwardPassSamplerSlotLimit> initialized {};
	for (std::size_t index = 0; index < Material::TextureSlotCount; ++index) {
		const auto slot = static_cast<Material::TextureSlot>(index);
		const std::uint32_t binding = forwardSamplerSlotFor(slot);
		if (binding == 0u || initialized[binding]) continue;
		result.slots[binding] = Material::samplerFor(material, slot);
		initialized[binding] = true;
	}
	// A shared family channel (for example clearcoat/clearcoatRoughness/clearcoatNormal) uses
	// the sampler of the first bound slot in it; an unbound family keeps the override/default.
	std::array<bool, ForwardPassSamplerSlotLimit> chosen {};
	for (std::size_t index = 0; index < Material::TextureSlotCount; ++index) {
		const auto slot = static_cast<Material::TextureSlot>(index);
		const std::uint32_t binding = forwardSamplerSlotFor(slot);
		if (binding == 0u || chosen[binding]) continue;
		const Material::TextureBinding& texture = Material::textureAt(material, slot);
		if (!texture.isBound()) continue;
		result.slots[binding] = Material::samplerFor(material, texture);
		chosen[binding] = true;
	}
	return result;
}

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

FrameUniforms portalChildFrame(const FrameUniforms& parent, const PortalChildPass& pass) noexcept
{
	FrameUniforms frame = parent;
	frame.viewProjection = pass.viewProjection;
	if (pass.view != nullptr)
		frame.cameraPosition = glm::fvec4(pass.view->eye, 0.0f);
	return frame;
}

ForwardPass::ForwardPass() = default;
ForwardPass::~ForwardPass() = default;
ForwardPass::ForwardPass(ForwardPass&&) noexcept = default;
ForwardPass& ForwardPass::operator=(ForwardPass&&) noexcept = default;

ForwardPass ForwardPass::create(ResourceFactory& factory, const Pipeline& pipeline, bool skinned,
				GraphicsPipelineCache* cache)
{
	return build(factory, pipeline, skinned, SkinPaletteForm::Matrix,
				 SkinPaletteBinding::StorageBuffer, false, false, cache);
}

ForwardPass ForwardPass::createInstanced(ResourceFactory& factory, const Pipeline& pipeline,
									   GraphicsPipelineCache* cache)
{
	return build(factory, pipeline, false, SkinPaletteForm::Matrix,
				 SkinPaletteBinding::StorageBuffer, true, false, cache);
}

ForwardPass ForwardPass::createInstancedMorphed(ResourceFactory& factory,
		const Pipeline& pipeline, GraphicsPipelineCache* cache)
{
	return build(factory, pipeline, false, SkinPaletteForm::Matrix,
				 SkinPaletteBinding::StorageBuffer, true, true, cache);
}

ForwardPass ForwardPass::createMorphed(ResourceFactory& factory, const Pipeline& pipeline,
		bool skinned, GraphicsPipelineCache* cache)
{
	return build(factory, pipeline, skinned, SkinPaletteForm::Matrix,
				 SkinPaletteBinding::StorageBuffer, false, true, cache);
}

ForwardPass ForwardPass::createSkinned(ResourceFactory& factory, const Pipeline& pipeline,
		SkinPaletteForm form, SkinPaletteBinding binding, GraphicsPipelineCache* cache)
{
	return build(factory, pipeline, true, form, binding, false, false, cache);
}

ForwardPass ForwardPass::createMorphedSkinned(ResourceFactory& factory,
		const Pipeline& pipeline, SkinPaletteForm form, SkinPaletteBinding binding,
		GraphicsPipelineCache* cache)
{
	return build(factory, pipeline, true, form, binding, false, true, cache);
}

ForwardPass ForwardPass::createInstancedSkinned(ResourceFactory& factory,
		const Pipeline& pipeline, SkinPaletteForm form, SkinPaletteBinding binding,
		GraphicsPipelineCache* cache)
{
	return build(factory, pipeline, true, form, binding, true, false, cache);
}

ForwardPass ForwardPass::createInstancedMorphedSkinned(ResourceFactory& factory,
		const Pipeline& pipeline, SkinPaletteForm form, SkinPaletteBinding binding,
		GraphicsPipelineCache* cache)
{
	return build(factory, pipeline, true, form, binding, true, true, cache);
}

ForwardPass ForwardPass::build(ResourceFactory& factory, const Pipeline& pipeline, bool skinned,
								SkinPaletteForm paletteForm, SkinPaletteBinding paletteBinding,
								bool instanced, bool morphing, GraphicsPipelineCache* cache)
{
	if (pipeline.shaderBinaries().empty()) {
		throw std::invalid_argument("ForwardPass: the pipeline has no shader binary");
	}

	ForwardPass pass;
	pass.factory_ = &factory;
	pass.pipeline_ = pipeline;
	pass.skinning_ = skinned;
	pass.paletteForm_ = paletteForm;
	pass.paletteBinding_ = paletteBinding;
	pass.instanced_ = instanced;
	pass.morphing_ = morphing;

	auto layout = std::make_shared<Layout>();
	layout->binaries = pass.pipeline_.shaderDescriptors();
	// A copy: `Pipeline::vertexInput()` returns a descriptor by value, and the create command keeps
	// the pointer. The span inside still points at `pass.pipeline_`, which outlives submission.
	layout->vertexInput = pass.pipeline_.vertexInput();
	layout->binding.uniformBuffers = layout->uniformBuffers.data();
	layout->binding.uniformBufferCount = morphing ? 7u : 6u;
	layout->binding.sampledTextures = layout->sampledTextures.data();
	// The palette fallback row is the last entry and is declared only when the pass reads its
	// palette from the texture: a storage-buffer pass never consumes it.
	layout->binding.sampledTextureCount =
		static_cast<std::uint32_t>(layout->sampledTextures.size())
		- (skinned && paletteBinding == SkinPaletteBinding::Texture ? 0u : 1u);
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = static_cast<std::uint32_t>(layout->samplers.size());
	// The palette slot is harmless for an unskinned pass: a one-word fallback keeps the declared
	// descriptor valid, and the vertex shader never selects it.
	if (!morphing) {
		// The morph slot is vertex-stage only: a non-morph pipeline declares 0..5 and 7, 8.
		std::rotate(layout->storageBuffers.begin() + 6, layout->storageBuffers.begin() + 7,
				layout->storageBuffers.end());
	}
	layout->binding.storageBuffers = layout->storageBuffers.data();
	layout->binding.storageBufferCount = morphing ? 9u : 8u;
	factory.retain(layout);

	if (cache != nullptr) {
		pass.borrowedPipeline_ = cache->acquire(factory, "LotteForwardPass", pass.pipeline_,
						      &layout->binding, 0, skinned);
		pass.cachedPipeline_ = pass.borrowedPipeline_;
	} else {
		pass.pipelineHandle_ = factory.createPipeline(
			"LotteForwardPass", layout->binaries.data(),
			static_cast<std::uint32_t>(layout->binaries.size()), &layout->vertexInput,
			&layout->binding);
	}
	// `setRenderState` acquires a state-baked pipeline with the same binding layout, so the pass
	// keeps the layout block it created (already retained by the factory).
	pass.layout_ = layout;
	// Nearest for the depth comparison - a filtered depth fetch would average the stored depths and
	// turn every caster's silhouette into a ramp the bias was never tuned for.
	pass.shadowSampler_ =
		factory.createSampler(Kld::SamplerFiltering::NEAREST, Kld::SamplerWrapping::CLAMP_TO_EDGE);
	// Linear and wrapping for the base colour: a level's textures tile and a nearest fetch would
	// turn a tiled wall into blocks the size of its texels.
	pass.baseSampler_ =
		factory.createSampler(Kld::SamplerFiltering::LINEAR_MIPMAP_LINEAR, Kld::SamplerWrapping::REPEAT);
	pass.environmentSampler_ =
		factory.createSampler(Kld::SamplerFiltering::LINEAR_MIPMAP_LINEAR,
				      Kld::SamplerWrapping::CLAMP_TO_EDGE);
	// One black 1x1 cube keeps the environment binding valid even when the caller has no sky.
	{
		static const std::array<std::uint8_t, 4> blackFace { 0u, 0u, 0u, 255u };
		Lotte::Texture cube = Lotte::KldOopDetail::createTextureCube(
			factory.commands(), Kld::TextureFormat::RGBA8U, 1, false, 1);
		const std::array<Kld::TextureCubeFace, 6> faces {
			Kld::TextureCubeFace::PositiveX, Kld::TextureCubeFace::NegativeX,
			Kld::TextureCubeFace::PositiveY, Kld::TextureCubeFace::NegativeY,
			Kld::TextureCubeFace::PositiveZ, Kld::TextureCubeFace::NegativeZ,
		};
		for (const Kld::TextureCubeFace face : faces) {
			cube.updateCubeFace(face, Kld::TextureFormat::RGBA8U, 0, 0, 0, 1, 1,
					    blackFace.data());
		}
		pass.environmentFallback_ = std::move(cube);
	}
	// One black 1x1x6 array keeps the precomputed IBL bindings valid when no set is supplied.
	{
		static const std::array<std::uint8_t, 6u * 4u> blackArray {
			0u, 0u, 0u, 255u, 0u, 0u, 0u, 255u, 0u, 0u, 0u, 255u,
			0u, 0u, 0u, 255u, 0u, 0u, 0u, 255u, 0u, 0u, 0u, 255u,
		};
		pass.environmentArrayFallback_ = factory.createTexture2DArray(
			Kld::TextureFormat::RGBA8U, 1, 1, 6, blackArray.data());
	}
	// One-word storage-buffer descriptors keep the declared cluster/palette bindings valid when
	// the caller has no compute producer or no skin palette.
	pass.clusterCountsFallback_ = factory.createBuffer(
		static_cast<std::uint32_t>(sizeof(std::uint32_t) * 16u * 8u * 24u),
		Kld::BUFFER_USAGE_STORAGE);
	pass.clusterIndicesFallback_ = factory.createBuffer(
		static_cast<std::uint32_t>(sizeof(std::uint32_t) * 16u * 8u * 24u
					   * MaxPunctualLights),
		Kld::BUFFER_USAGE_STORAGE);
	pass.paletteFallback_ = factory.createBuffer(
		static_cast<std::uint32_t>(sizeof(glm::mat4)), Kld::BUFFER_USAGE_STORAGE);
	// One identity `InstanceRecord` in its texel form keeps the slot-1 binding valid for a pass
	// that never declares the instanced vertex module.
	{
		const InstanceRecord identity {};
		pass.instanceFallbackData_ = std::make_shared<std::vector<glm::fvec4>>(
			instanceTexels(std::span<const InstanceRecord>(&identity, 1)));
		pass.instanceFallback_ = factory.createBuffer(
			static_cast<std::uint32_t>(sizeof(glm::fvec4) * InstanceTexels),
			Kld::BUFFER_USAGE_STORAGE, pass.instanceFallbackData_->data(),
			pass.instanceFallbackData_);
	}
	// A zeroed probe grid keeps the slot-5 binding valid for callers that set no probe buffer;
	// the shader's `probeBoundsMin.w`/`probeCounts.x` gate keeps the constant ambient term active.
	pass.probeFallbackData_ = std::make_shared<std::vector<glm::fvec4>>(
		ForwardPassProbeLimit * Lotte::Material::ShProbeFloat4s, glm::fvec4(0.0f));
	pass.probeFallback_ = factory.createBuffer(
		static_cast<std::uint32_t>(sizeof(glm::fvec4) * ForwardPassProbeLimit * Lotte::Material::ShProbeFloat4s),
		Kld::BUFFER_USAGE_STORAGE, pass.probeFallbackData_->data(), pass.probeFallbackData_);
	// A zeroed cascade ladder header reads as "no cascade bound": the read-out binds these at
	// slots 7 and 8 until `setCascadeBuffer` hands it a chain.
	pass.cascadeLadderFallbackData_ = std::make_shared<std::vector<glm::fvec4>>(
		std::size_t(3u) * (ForwardPassCascadeMaxLevels + 1u), glm::fvec4(0.0f));
	pass.cascadeLadderFallback_ = factory.createBuffer(
		static_cast<std::uint32_t>(sizeof(glm::fvec4) * pass.cascadeLadderFallbackData_->size()),
		Kld::BUFFER_USAGE_STORAGE, pass.cascadeLadderFallbackData_->data(),
		pass.cascadeLadderFallbackData_);
	pass.cascadeIntervalFallbackData_ = std::make_shared<std::vector<glm::fvec4>>(1u,
		glm::fvec4(0.0f));
	pass.cascadeIntervalFallback_ = factory.createBuffer(
		static_cast<std::uint32_t>(sizeof(glm::fvec4)),
		Kld::BUFFER_USAGE_STORAGE, pass.cascadeIntervalFallbackData_->data(),
		pass.cascadeIntervalFallbackData_);
	// The 64 x 64 LTC area-light table at storage slot 3: decoded from the bundled Heitz data,
	// two `float4` texels per cell, so `lambert.frag` evaluates LTC without extra samplers.
	pass.ltcTableData_ = std::make_shared<std::vector<glm::fvec4>>(Material::ltcTableTexels());
	pass.ltcTableBuffer_ = factory.createBuffer(
		static_cast<std::uint32_t>(sizeof(glm::fvec4) * pass.ltcTableData_->size()),
		Kld::BUFFER_USAGE_STORAGE, pass.ltcTableData_->data(), pass.ltcTableData_);
	// A zero-light block is the steady-state default for callers that never set one (the floor
	// scene), and it gives every draw a valid `b2` binding.
	pass.uploadLights(PunctualLightBlock {});
	pass.uploadMaterialSurface(MaterialSurfaceUniforms {});
	pass.uploadObject(ObjectUniforms {});
	if (morphing) {
		pass.morphFallback_ = factory.createBuffer(
			static_cast<std::uint32_t>(sizeof(glm::fvec4)), Kld::BUFFER_USAGE_STORAGE);
		pass.uploadMorphUniforms(MorphUniforms {});
	}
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

void ForwardPass::setLights(const PunctualLightBlock& lights)
{
	uploadLights(lights);
}

void ForwardPass::setMaterialSurface(const MaterialSurfaceUniforms& materialSurface)
{
	uploadMaterialSurface(materialSurface);
}

ForwardPass ForwardPass::createFromShaders(ResourceFactory& factory,
											const ShaderLibrary& library,
											const Material::CustomShaderSpec& spec,
											std::vector<Kld::AttributeDescriptor> attributes,
											std::size_t stride,
											bool skinned,
											GraphicsPipelineCache* cache,
											std::string_view fallbackVertex,
											std::string_view fallbackFragment)
{
	Pipeline pipeline = library.buildGraphicsPipeline(
		spec, std::move(attributes), stride, 0u, fallbackVertex, fallbackFragment);
	return ForwardPass::create(factory, pipeline, skinned, cache);
}

Kld::HandleId ForwardPass::setRenderState(MaterialPipelineCache& cache,
					  const Material::RenderState& state,
					  Kld::FrontFace frontFace)
{
	if (!isValid() || layout_ == nullptr || factory_ == nullptr) {
		throw std::logic_error("ForwardPass: the pass is invalid");
	}
	// One backend pipeline per (shader, layout, state) - the cache returns the same handle for the
	// same material state, and the bind alone carries that state from then on.
	cachedPipeline_ = cache.acquire(*factory_, "LotteForwardPass", pipeline_, state, frontFace,
					&layout_->binding, 0, skinning_);
	return cachedPipeline_;
}

void ForwardPass::clearRenderState() noexcept
{
	cachedPipeline_ = borrowedPipeline_;
}

Kld::HandleId ForwardPass::setCustomPipeline(const Pipeline* customPipeline,
											 MaterialPipelineCache& cache,
											 const Material::RenderState& state,
											 Kld::FrontFace frontFace)
{
	if (!isValid() || layout_ == nullptr || factory_ == nullptr) {
		throw std::logic_error("ForwardPass: the pass is invalid");
	}
	const Pipeline& active = customPipeline != nullptr ? *customPipeline : pipeline_;
	cachedPipeline_ = cache.acquire(*factory_, "LotteForwardPassCustom", active, state, frontFace,
									&layout_->binding, 0, skinning_);
	return cachedPipeline_;
}

void ForwardPass::setObjectUniforms(const ObjectUniforms& object)
{
	uploadObject(object);
}

void ForwardPass::uploadObject(const ObjectUniforms& object)
{
	if (hasObject_
	    && std::memcmp(&object, &lastObject_, sizeof(ObjectUniforms)) == 0)
		return;
	objectData_ = std::make_shared<ObjectUniforms>(object);
	objectBuffer_ = factory_->createBuffer(
		static_cast<std::uint32_t>(sizeof(ObjectUniforms)),
		Kld::BUFFER_USAGE_UNIFORM, objectData_.get(), objectData_);
	lastObject_ = object;
	hasObject_ = true;
}

void ForwardPass::setMorphTargets(const UploadedMorphTargets* targets, std::uint32_t vertexBase)
{
	if (!morphing_)
		return;
	if (targets == nullptr || !targets->isValid()) {
		morphBuffer_ = 0;
		morphBytes_ = 0;
		uploadMorphUniforms(MorphUniforms {});
		return;
	}
	morphBuffer_ = targets->handle();
	morphBytes_ = targets->byteSize();
	uploadMorphUniforms(targets->uniforms(vertexBase));
}

void ForwardPass::uploadMorphUniforms(const MorphUniforms& morph)
{
	if (hasMorph_ && std::memcmp(&morph, &lastMorph_, sizeof(MorphUniforms)) == 0)
		return;
	morphUniformData_ = std::make_shared<MorphUniforms>(morph);
	morphUniformBuffer_ = factory_->createBuffer(
		static_cast<std::uint32_t>(sizeof(MorphUniforms)),
		Kld::BUFFER_USAGE_UNIFORM, morphUniformData_.get(), morphUniformData_);
	lastMorph_ = morph;
	hasMorph_ = true;
}

void ForwardPass::uploadMaterialSurface(const MaterialSurfaceUniforms& materialSurface)
{
	if (hasMaterialSurface_ && sameMaterialSurface(lastMaterialSurface_, materialSurface))
		return;
	materialSurfaceData_ = std::make_shared<MaterialSurfaceUniforms>(materialSurface);
	materialSurfaceBuffer_ = factory_->createBuffer(
		static_cast<std::uint32_t>(sizeof(MaterialSurfaceUniforms)),
		Kld::BUFFER_USAGE_UNIFORM, materialSurfaceData_.get(), materialSurfaceData_);
	lastMaterialSurface_ = materialSurface;
	hasMaterialSurface_ = true;
}

void ForwardPass::uploadLights(const PunctualLightBlock& lights)
{
	if (hasLights_ && std::memcmp(&lastLights_, &lights, sizeof(PunctualLightBlock)) == 0) {
		return;
	}
	lightsData_ = std::make_shared<PunctualLightBlock>(lights);
	lightsBuffer_ = factory_->createBuffer(static_cast<std::uint32_t>(sizeof(PunctualLightBlock)),
		Kld::BUFFER_USAGE_UNIFORM, lightsData_.get(), lightsData_);
	lastLights_ = lights;
	hasLights_ = true;
	++lightsVersion_;
}

void ForwardPass::record(const RenderTarget& target, const FrameUniforms& frame,
						 const Material::SurfaceConstants& surface, const MeshView& mesh,
						 const MeshDrawRange& range, Kld::HandleId shadowDepthMap,
						 const RenderPassOptions& options)
{
	const std::array<Kld::HandleId, 3> shadows { shadowDepthMap, 0, 0 };
	recordDraw(target, frame, surface, mesh, range, nullptr, nullptr, shadows,
		MaterialTextureHandles{}, MaterialSamplerDescriptions{}, options);
}

void ForwardPass::record(const RenderTarget& target, const FrameUniforms& frame,
						 const Material::SurfaceConstants& surface, const MeshView& mesh,
						 const MeshDrawRange& range, Kld::HandleId shadowDepthMap,
						 const MaterialTextureHandles& textures, const RenderPassOptions& options)
{
	const std::array<Kld::HandleId, 3> shadows { shadowDepthMap, 0, 0 };
	recordDraw(target, frame, surface, mesh, range, nullptr, nullptr, shadows, textures,
		MaterialSamplerDescriptions{}, options);
}

void ForwardPass::record(const RenderTarget& target, const FrameUniforms& frame,
					 const Material::SurfaceConstants& surface, const MeshView& mesh,
					 const MeshDrawRange& range,
					 const std::array<Kld::HandleId, 3>& shadowDepthMaps,
					 const MaterialTextureHandles& textures, const RenderPassOptions& options)
{
	recordDraw(target, frame, surface, mesh, range, nullptr, nullptr, shadowDepthMaps, textures,
		MaterialSamplerDescriptions{}, options);
}

void ForwardPass::record(const RenderTarget& target, const FrameUniforms& frame,
				 const Material::SurfaceConstants& surface, const MeshView& mesh,
				 const MeshDrawRange& range,
				 const std::array<Kld::HandleId, 3>& shadowDepthMaps,
				 const MaterialTextureHandles& textures,
				 const MaterialSamplerDescriptions& samplers,
				 const RenderPassOptions& options)
{
	recordDraw(target, frame, surface, mesh, range, nullptr, nullptr, shadowDepthMaps, textures,
		samplers, options);
}

void ForwardPass::record(const RenderTarget& target, const FrameUniforms& frame,
						 const Material::SurfaceConstants& surface, const MeshView& mesh,
						 const MeshDrawRange& range, Kld::HandleId shadowDepthMap,
						 Kld::HandleId baseColourTexture, const RenderPassOptions& options)
{
	const std::array<Kld::HandleId, 3> shadows { shadowDepthMap, 0, 0 };
	recordDraw(target, frame, surface, mesh, range, nullptr, nullptr, shadows,
		MaterialTextureHandles{ baseColourTexture }, MaterialSamplerDescriptions{}, options);
}

void ForwardPass::record(const RenderTarget& target, const FrameUniforms& frame,
						 const Material::SurfaceConstants& surface, const MeshView& mesh,
						 const MeshDrawRange& range, UploadedSkinPalette& palette,
						 const RenderPassOptions& options)
{
	// The skinned path has no shadow overload yet: a skinned caster needs the palette bound in the
	// shadow pass too, which is a change to `ShadowPass`, not a second argument here.
	const std::array<Kld::HandleId, 3> shadows { 0, 0, 0 };
	recordDraw(target, frame, surface, mesh, range, &palette, nullptr, shadows,
		MaterialTextureHandles{}, MaterialSamplerDescriptions{}, options);
}

void ForwardPass::record(const RenderTarget& target, const FrameUniforms& frame,
						 const Material::SurfaceConstants& surface, const MeshView& mesh,
						 const MeshDrawRange& range, UploadedSkinPaletteTexture& palette,
						 const RenderPassOptions& options)
{
	const std::array<Kld::HandleId, 3> shadows { 0, 0, 0 };
	recordDraw(target, frame, surface, mesh, range, nullptr, &palette, shadows,
		MaterialTextureHandles{}, MaterialSamplerDescriptions{}, options);
}

void ForwardPass::record(const RenderTarget& target, const FrameUniforms& frame,
						 const Material::SurfaceConstants& surface, const MeshView& mesh,
						 const MeshDrawRange& range, UploadedSkinPalette& palette,
						 const std::array<Kld::HandleId, 3>& shadowDepthMaps,
						 const MaterialTextureHandles& textures,
						 const MaterialSamplerDescriptions& samplers,
						 const RenderPassOptions& options)
{
	recordDraw(target, frame, surface, mesh, range, &palette, nullptr, shadowDepthMaps, textures,
		samplers, options);
}

void ForwardPass::record(const RenderTarget& target, const FrameUniforms& frame,
						 const Material::SurfaceConstants& surface, const MeshView& mesh,
						 const MeshDrawRange& range, UploadedSkinPaletteTexture& palette,
						 const std::array<Kld::HandleId, 3>& shadowDepthMaps,
						 const MaterialTextureHandles& textures,
						 const MaterialSamplerDescriptions& samplers,
						 const RenderPassOptions& options)
{
	recordDraw(target, frame, surface, mesh, range, nullptr, &palette, shadowDepthMaps, textures,
		samplers, options);
}

Kld::HandleId ForwardPass::shadowTexture(Kld::HandleId shadowDepthMap)
{
	if (shadowDepthMap != 0) {
		return shadowDepthMap;
	}
	if (!shadowFallback_) {
		// The texel is `1.0`, the depth of "nothing was rendered here", so a shader that ignored
		// `shadowParameters.x` would still read a lit surface rather than a black one.
		shadowFallbackData_ = std::make_shared<float>(1.0f);
		shadowFallback_.emplace(factory_->createTexture2D(
			Kld::TextureFormat::R32F, 1, 1, shadowFallbackData_.get()));
	}
	return shadowFallback_->id();
}

Kld::HandleId ForwardPass::baseTexture(Kld::HandleId baseColourTexture)
{
	if (baseColourTexture != 0) {
		return baseColourTexture;
	}
	if (!baseFallback_) {
		// White is the neutral element of the albedo product: a material without a texture renders
		// exactly what it did before this binding existed.
		// `RGBA8U` rather than a float format: this is a colour, it is 4 bytes, and every backend
		// in this tree has an 8-bit RGBA path - a float fallback would be a format question asked
		// of the device for no benefit. The pixels are static storage because the create command
		// keeps the pointer until the frame submits.
		static const std::array<std::uint8_t, 4> white { 255u, 255u, 255u, 255u };
		baseFallback_.emplace(factory_->createTexture2D(Kld::TextureFormat::RGBA8U, 1, 1,
			white.data()));
	}
	return baseFallback_->id();
}

Kld::HandleId ForwardPass::whiteTexture(Kld::HandleId texture)
{
	if (texture != 0)
		return texture;
	if (!whiteFallback_) {
		static const std::array<std::uint8_t, 4> white { 255u, 255u, 255u, 255u };
		whiteFallback_.emplace(factory_->createTexture2D(Kld::TextureFormat::RGBA8U, 1, 1,
			white.data()));
	}
	return whiteFallback_->id();
}

Kld::HandleId ForwardPass::flatNormalTexture(Kld::HandleId texture)
{
	if (texture != 0)
		return texture;
	if (!flatNormalFallback_) {
		static const std::array<std::uint8_t, 4> flat { 128u, 128u, 255u, 255u };
		flatNormalFallback_.emplace(factory_->createTexture2D(Kld::TextureFormat::RGBA8U, 1, 1,
			flat.data()));
	}
	return flatNormalFallback_->id();
}

Kld::HandleId ForwardPass::blackTexture(Kld::HandleId texture)
{
	if (texture != 0)
		return texture;
	if (!blackFallback_) {
		static const std::array<std::uint8_t, 4> black { 0u, 0u, 0u, 255u };
		blackFallback_.emplace(factory_->createTexture2D(Kld::TextureFormat::RGBA8U, 1, 1,
			black.data()));
	}
	return blackFallback_->id();
}

Kld::HandleId ForwardPass::samplerHandle(const Material::SamplerDescription& description)
{
	if (description == Material::defaultSampler) {
		return baseSampler_.id();
	}
	for (const auto& entry : materialSamplers_) {
		if (entry.first == description) {
			return entry.second.id();
		}
	}
	Sampler created = factory_->createSampler(description);
	const Kld::HandleId id = created.id();
	materialSamplers_.emplace_back(description, std::move(created));
	return id;
}

namespace {

bool hasNonIdentityUvTransform(const MaterialSurfaceUniforms& m) noexcept
{
	for (std::size_t i = 0u; i < 20u; ++i) {
		const glm::fvec4& r0 = m.uvRow0[i];
		const glm::fvec4& r1 = m.uvRow1[i];
		if (r0.x != 1.0f || r0.y != 0.0f || r0.z != 0.0f || r0.w != 0.0f
			|| r1.x != 0.0f || r1.y != 1.0f || r1.z != 0.0f || r1.w != 0.0f) {
			return true;
		}
	}
	return false;
}

void populateShaderFlags(MaterialSurfaceUniforms& m, const MaterialTextureHandles& textures,
						 bool ssdEnabled) noexcept
{
	constexpr std::uint32_t kManagedBits = 8u | 16u | 32u | 64u | 128u | 256u | 512u | 1024u;
	std::uint32_t flags =
		static_cast<std::uint32_t>(std::max(m.surface.z, 0.0f) + 0.5f) & ~kManagedBits;
	if (textures.normal != 0u || m.detail.w > 0.0f) {
		flags |= 8u;
	}
	if (textures.heightMap != 0u || m.surface.w > 0.0f) {
		flags |= 16u;
	}
	if (textures.specular != 0u) {
		flags |= 32u;
	}
	if (textures.specularColour != 0u) {
		flags |= 64u;
	}
	if (textures.metallicRoughness != 0u) {
		flags |= 128u;
	}
	if (hasNonIdentityUvTransform(m)) {
		flags |= 256u;
	}
	if (ssdEnabled) {
		flags |= 512u;
	}
	flags |= 1024u;
	m.surface.z = static_cast<float>(flags);
}

} // namespace

bool isCorePbrEligible(const FrameUniforms& frame, const Material::SurfaceConstants& /*surface*/,
					   const MaterialSurfaceUniforms& m, const MaterialTextureHandles& textures,
					   bool ssdEnabled) noexcept
{
	if (ssdEnabled) {
		return false;
	}
	// Frame-level features handled only by the full uber-shader (incl. legacy multi-texture cascades).
	if ((frame.probeBoundsMin.w > 0.5f && frame.probeCounts.x > 0.5f)
		|| frame.probeCounts.w > 0.5f
		|| frame.shadowQuality.w >= 0.5f
		|| frame.alphaTestParameters.x > 0.5f
		|| (frame.shadowParameters.x >= 0.5f && frame.shadowAtlas.x < 0.5f
			&& frame.shadowCascadeSplits.z >= 1.5f)) {
		return false;
	}
	// Extended material lobes / parallax / portal / bound detail or macro maps.
	if (m.clearcoat.x > 0.0f
		|| m.sheen.x > 0.0f || m.sheen.y > 0.0f || m.sheen.z > 0.0f
		|| m.transmission.x > 0.0f || m.transmission.y > 0.0f || m.transmission.w > 0.0f
		|| m.anisotropy.x > 0.0f
		|| m.scatter.w > 0.0f
		|| (m.detail.z >= 0.5f && ((m.detail.x > 0.0f && textures.detail != 0u)
			|| (m.detail.w > 0.0f && textures.detailNormal != 0u)))
		|| (m.macro.x > 0.0f && textures.macro != 0u)
		|| m.portal.x > 0.5f
		|| m.surface.w > 0.0f
		|| textures.specular != 0u
		|| textures.specularColour != 0u) {
		return false;
	}
	return true;
}

namespace {

bool sameRenderState(const Material::RenderState& a, const Material::RenderState& b) noexcept
{
	return std::memcmp(&a, &b, sizeof(Material::RenderState)) == 0;
}

} // namespace

void ForwardPass::recordDraw(const RenderTarget& target, const FrameUniforms& frame,
							 const Material::SurfaceConstants& surface, const MeshView& mesh,
							 const MeshDrawRange& range, UploadedSkinPalette* palette,
							 UploadedSkinPaletteTexture* paletteTexture,
							 const std::array<Kld::HandleId, 3>& shadowDepthMaps,
							 const MaterialTextureHandles& textures,
							 const MaterialSamplerDescriptions& samplers,
							 const RenderPassOptions& options)
{
	if (!isValid() || factory_ == nullptr) {
		throw std::logic_error("ForwardPass: the pass is invalid");
	}
	if (palette != nullptr && !skinning_) {
		throw std::logic_error("ForwardPass: the pipeline was not created for skinning");
	}
	if (palette != nullptr && paletteBinding_ != SkinPaletteBinding::StorageBuffer) {
		throw std::logic_error("ForwardPass: the palette is a storage buffer but the pass "
								 "reads a palette texture");
	}
	if (palette != nullptr && palette->form() != paletteForm_) {
		throw std::logic_error("ForwardPass: the palette's form is not the one the pipeline "
								 "declares");
	}
	if (palette != nullptr && !palette->isValid()) {
		throw std::logic_error("ForwardPass: the skin palette has no storage buffer");
	}
	if (paletteTexture != nullptr && !skinning_) {
		throw std::logic_error("ForwardPass: the pipeline was not created for skinning");
	}
	if (paletteTexture != nullptr && paletteBinding_ != SkinPaletteBinding::Texture) {
		throw std::logic_error("ForwardPass: the palette is a texture but the pass reads a "
								 "palette storage buffer");
	}
	if (paletteTexture != nullptr && paletteTexture->form() != paletteForm_) {
		throw std::logic_error("ForwardPass: the palette's form is not the one the pipeline "
								 "declares");
	}
	if (paletteTexture != nullptr && !paletteTexture->isValid()) {
		throw std::logic_error("ForwardPass: the skin palette has no texture");
	}
	if (instanced_ && instanceBuffer_ == 0) {
		throw std::logic_error("ForwardPass: the instanced pipeline has no instance buffer");
	}
	if (instanced_ && range.instanceCount > instanceCount_) {
		throw std::logic_error("ForwardPass: the draw asks for more instances than were uploaded");
	}
	if (!instanced_ && range.instanceCount > 1) {
		throw std::logic_error("ForwardPass: the pipeline was not created for instancing");
	}
	if (!mesh.isValid() || range.indexCount == 0) {
		// Nothing to draw: opening a pass that would clear the target is a different decision from
		// drawing zero triangles, and it belongs to the caller.
		return;
	}
	const bool hasCascadeForFrame = cascadeLadder_ != 0 && cascadeLadderBytes_ != 0
		&& cascadeIntervals_ != 0 && cascadeIntervalBytes_ != 0;
	FrameUniforms patchedFrame = frame;
	patchedFrame.probeCounts.w = hasCascadeForFrame ? 1.0f : 0.0f;
	uploadFrame(patchedFrame);
	uploadSurface(surface);
	// A texture cannot be created inside a render pass either, so the fallback (if this frame needs
	// one) is recorded before the pass opens, exactly like the two uniform uploads.
	std::array<Kld::HandleId, 3> shadows {};
	for (std::size_t index = 0; index < shadows.size(); ++index) {
		shadows[index] = shadowTexture(shadowDepthMaps[index]);
	}
	const MaterialSurfaceUniforms baseSurface =
		(hasMaterialSurface_ && materialSurfaceData_ != nullptr)
			? *materialSurfaceData_ : MaterialSurfaceUniforms {};
	MaterialSurfaceUniforms effectiveSurface = baseSurface;
	if (effectiveSurface.portal.x > 0.5f) {
		effectiveSurface.portal.y = target.width() > 0 ? 1.0f / float(target.width()) : 0.0f;
		effectiveSurface.portal.z = target.height() > 0 ? 1.0f / float(target.height()) : 0.0f;
	}
	populateShaderFlags(effectiveSurface, textures, ssdEnabled_);
	if (!hasMaterialSurface_ || !sameMaterialSurface(baseSurface, effectiveSurface)) {
		uploadMaterialSurface(effectiveSurface);
	}
	// Materialise the shared fully-lit fallback before the pass opens: creating a texture inside
	// a render pass is invalid, and a frame with no spot/point maps still needs a descriptor.
	const Kld::HandleId depthFallback = shadowTexture(0);
	const std::array<Kld::HandleId, 5> maps {
		baseTexture(textures.baseColour),
		whiteTexture(textures.metallicRoughness),
		flatNormalTexture(textures.normal),
		whiteTexture(textures.occlusion),
		whiteTexture(textures.emissive),
	};
	const auto halfGrayTexture = [&](Kld::HandleId texture) {
		if (texture != 0)
			return texture;
		if (!halfGrayFallback_) {
			static const std::array<std::uint8_t, 4> gray { 128u, 128u, 128u, 255u };
			halfGrayFallback_.emplace(factory_->createTexture2D(
				Kld::TextureFormat::RGBA8U, 1, 1, gray.data()));
		}
		return halfGrayFallback_->id();
	};
	const auto anisotropyTexture = [&](Kld::HandleId texture) {
		if (texture != 0)
			return texture;
		if (!anisotropyFallback_) {
			static const std::array<std::uint8_t, 4> direction { 255u, 128u, 255u, 255u };
			anisotropyFallback_.emplace(factory_->createTexture2D(
				Kld::TextureFormat::RGBA8U, 1, 1, direction.data()));
		}
		return anisotropyFallback_->id();
	};
	const std::array<Kld::HandleId, 13> extensionMaps {
		whiteTexture(textures.clearcoat),
		whiteTexture(textures.clearcoatRoughness),
		flatNormalTexture(textures.clearcoatNormal),
		whiteTexture(textures.sheenColour),
		whiteTexture(textures.sheenRoughness),
		whiteTexture(textures.transmission),
		whiteTexture(textures.thickness),
		whiteTexture(textures.iridescence),
		halfGrayTexture(textures.iridescenceThickness),
		anisotropyTexture(textures.anisotropy),
		whiteTexture(textures.specular),
		whiteTexture(textures.specularColour),
		whiteTexture(textures.multiscatterColour),
	};
	// The cluster map also has a fallback that must be created outside the render pass.
	const Kld::HandleId cluster = clusterTexture_ != 0 ? clusterTexture_ : blackTexture(0);

	CommandBuffer& commands = factory_->commands();
	// The palette update is recorded before the pass opens, like the uniform uploads: a buffer
	// update is not a command that may appear between BeginRenderPass and EndRenderPass.
	if (palette != nullptr) {
		palette->recordUpdate(commands);
	}
	if (paletteTexture != nullptr) {
		paletteTexture->recordUpdate(commands);
	}
	// A sampler cannot be created inside a render pass either. Resolve every material channel
	// here, before the pass opens, with one cached Kaldi sampler per distinct description.
	std::array<Kld::HandleId, ForwardPassSamplerSlotLimit> materialSamplerHandles {};
	for (std::uint32_t slot = 0; slot < ForwardPassSamplerSlotLimit; ++slot) {
		if (slot == 0u || slot == 6u) {
			continue; // shadow and environment/IBL/portal are pass-owned fixed samplers
		}
		materialSamplerHandles[slot] = samplerHandle(samplers.slots[slot]);
	}
	RenderPassScope pass = target.beginPass(commands, options);

	// Top-left pixels in, HAL rectangle out: the y flip is the convention object's job, never the
	// pass's (§7.2's trap list).
	const float height = static_cast<float>(target.height());
	const PixelRect viewport = factory_->conventions().halRect(
		PixelRect { 0.0f, 0.0f, static_cast<float>(target.width()), height }, height);
	KldOopDetail::setViewport(commands, viewport.x, viewport.y, viewport.width, viewport.height,
							  0.0f, 1.0f);

	commands.push({ Kld::Opcode::BindPipeline, { .opBindPipeline = { pipeline() } } });
	// One recorder for the mesh bindings, shared with every other draw path in this tree.
	Lotte::Gfx::recordBind(commands, mesh);
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 0, shadows[0], Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 7, shadows[1], Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 8, shadows[2], Kld::TextureBindingType::Texture2D } } });
	const Kld::HandleId spotShadow = spotShadowTexture_ != 0
		? spotShadowTexture_ : depthFallback;
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 9, spotShadow, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, shadowSampler_.id() } } });
	for (std::uint32_t slot = 0; slot < maps.size(); ++slot) {
		commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { slot + 1u, maps[slot], Kld::TextureBindingType::Texture2D } } });
		commands.push({ Kld::Opcode::BindSampler,
			{ .opBindSampler = { slot + 1u, materialSamplerHandles[slot + 1u] } } });
	}
	for (std::uint32_t slot = 0; slot < extensionMaps.size(); ++slot) {
		commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { 17u + slot, extensionMaps[slot],
								 Kld::TextureBindingType::Texture2D } } });
	}
	// Height map (slot 33): black means zero height, so parallax leaves the base UV
	// untouched for materials without a height texture.
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 33u, blackTexture(textures.heightMap),
			Kld::TextureBindingType::Texture2D } } });
	// Detail layer (slot 30): the layer has ONE sampled unit - the 32-unit fragment table is full
	// (docs/graphics/TEXTURE_SLOTS.md §1) - so the unit holds the detail NORMAL map when the
	// normal layer is active (`detail.w` > 0: the shader reads it as a unit normal through
	// `blendDetailNormal`) and the colour multiplier otherwise (white = the blend's identity).
	const bool detailNormalActive = hasMaterialSurface_ && materialSurfaceData_ != nullptr
		&& materialSurfaceData_->detail.w > 0.0f;
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 30u,
			detailNormalActive ? flatNormalTexture(textures.detailNormal)
								: whiteTexture(textures.detail),
			Kld::TextureBindingType::Texture2D } } });
	// Macro-variation layer (slot 31): white when unbound.
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 31u, whiteTexture(textures.macro),
							 Kld::TextureBindingType::Texture2D } } });
	// Portal/mirror target (slot 32): white when no portal target is bound.
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 32u, whiteTexture(textures.portal),
							 Kld::TextureBindingType::Texture2D } } });
	// Remaining material sampler channels 7..15 (clearcoat, sheen, transmission, iridescence,
	// anisotropy/multiscatter, specular, detail, macro, height). The core channels 1..5 were
	// bound beside their textures; channel 6 is the environment look below.
	for (std::uint32_t slot = 7u; slot < ForwardPassSamplerSlotLimit; ++slot) {
		commands.push({ Kld::Opcode::BindSampler,
			{ .opBindSampler = { slot, materialSamplerHandles[slot] } } });
	}
	// Environment cubemap (slot 10) and its sampler (slot 6). A zero handle binds the pass's
	// black cube; `environmentParameters.x` selects the fallback term, so the fetch is still valid.
	const Kld::HandleId environment = environmentTexture_ != 0
		? environmentTexture_ : environmentFallback_.id();
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 10, environment, Kld::TextureBindingType::TextureCube } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 6, environmentSampler_.id() } } });
	// Precomputed IBL (slots 12, 13, 14): the six-layer irradiance and prefiltered arrays and
	// the BRDF LUT, all sampled with the environment sampler. Zero handles bind the pass's black
	// array / black 1x1 fallback; `environmentParameters.x > 1.5` decides.
	const Kld::HandleId irradiance = irradianceCube_ != 0 ? irradianceCube_
		: environmentArrayFallback_.id();
	const Kld::HandleId prefiltered = prefilteredCube_ != 0 ? prefilteredCube_
		: environmentArrayFallback_.id();
	const Kld::HandleId brdfLut = brdfLut_ != 0 ? brdfLut_ : blackFallback_->id();
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 12u, irradiance, Kld::TextureBindingType::ArrayTexture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 13u, prefiltered, Kld::TextureBindingType::ArrayTexture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 14u, brdfLut, Kld::TextureBindingType::Texture2D } } });
	// The multi-light point-shadow atlas (slot 11): one 2D depth image holding four 3x2 face
	// blocks. Without an atlas the 1x1 "fully lit" fallback keeps the descriptor valid; the
	// shader's per-slot `pointShadowArrayParameters[slot].x` gate decides whether it is sampled.
	const Kld::HandleId pointAtlas = pointShadowAtlas_ != 0 ? pointShadowAtlas_ : depthFallback;
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 11u, pointAtlas, Kld::TextureBindingType::Texture2D } } });
	// Cluster light map. It is sampled with `Load`, so it needs a texture binding but no sampler;
	// a zero handle uses the black fallback and `clusterGrid.w == 0` keeps the fallback loop.
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 6, cluster, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { 0, frameBuffer_.id(), 0,
											   static_cast<std::uint32_t>(
												   sizeof(FrameUniforms)) } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { 1, surfaceBuffer_.id(), 0,
											   static_cast<std::uint32_t>(
												   sizeof(Material::SurfaceConstants)) } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { 2, lightsBuffer_.id(), 0,
									   static_cast<std::uint32_t>(
										   sizeof(PunctualLightBlock)) } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { 3, materialSurfaceBuffer_.id(), 0,
									   static_cast<std::uint32_t>(
										   sizeof(MaterialSurfaceUniforms)) } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 4, objectBuffer_.id(), 0,
			static_cast<std::uint32_t>(sizeof(ObjectUniforms)) } } });
	if (morphing_) {
		commands.push({ Kld::Opcode::BindUniformBuffer,
			{ .opBindUniformBuffer = { 5, morphUniformBuffer_.id(), 0,
				static_cast<std::uint32_t>(sizeof(MorphUniforms)) } } });
	}
	if (paletteTexture != nullptr) {
		// The vertex stage reads the palette at `SkinPaletteTextureSlot`; storage slot 0 keeps
		// its fallback, which this pipeline's vertex module never reads.
		commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { SkinPaletteTextureSlot, paletteTexture->textureHandle(),
								 Kld::TextureBindingType::Texture2D } } });
	}
	if (palette != nullptr) {
		commands.push({ Kld::Opcode::BindStorageBuffer,
						{ .opBindStorageBuffer = { 0, palette->bufferHandle(), 0,
												   palette->sizeBytes(),
												   Kld::StorageAccess::ReadOnly } } });
	} else {
		commands.push({ Kld::Opcode::BindStorageBuffer,
						{ .opBindStorageBuffer = { 0, paletteFallback_.id(), 0,
												   static_cast<std::uint32_t>(sizeof(glm::mat4)),
												   Kld::StorageAccess::ReadOnly } } });
	}
	commands.push({ Kld::Opcode::BindStorageBuffer,
					{ .opBindStorageBuffer = { 1,
										instanced_ ? instanceBuffer_ : instanceFallback_.id(), 0,
										instanced_
											? static_cast<std::uint32_t>(sizeof(glm::fvec4) * InstanceTexels
																		  * instanceCount_)
											: static_cast<std::uint32_t>(sizeof(glm::fvec4) * InstanceTexels),
										Kld::StorageAccess::ReadOnly } } });
	const Kld::HandleId clusterCounts =
		clusterCounts_ != 0 ? clusterCounts_ : clusterCountsFallback_.id();
	const Kld::HandleId clusterIndices =
		clusterIndices_ != 0 ? clusterIndices_ : clusterIndicesFallback_.id();
	commands.push({ Kld::Opcode::BindStorageBuffer,
					{ .opBindStorageBuffer = { 2, clusterCounts, 0,
											   static_cast<std::uint32_t>(sizeof(std::uint32_t) * 16u * 8u * 24u),
											   Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
					{ .opBindStorageBuffer = { 3, ltcTableBuffer_.id(), 0,
										   static_cast<std::uint32_t>(sizeof(glm::fvec4)
																   * ltcTableData_->size()),
										   Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
					{ .opBindStorageBuffer = { 4, clusterIndices, 0,
											   static_cast<std::uint32_t>(sizeof(std::uint32_t) * 16u * 8u * 24u
								   * MaxPunctualLights),
											   Kld::StorageAccess::ReadOnly } } });
	const bool hasProbeBuffer = probeBuffer_ != 0 && probeBytes_ != 0;
	commands.push({ Kld::Opcode::BindStorageBuffer,
					{ .opBindStorageBuffer = { 5,
												hasProbeBuffer ? probeBuffer_ : probeFallback_.id(), 0,
												hasProbeBuffer ? probeBytes_
															   : static_cast<std::uint32_t>(
																	 sizeof(glm::fvec4) * ForwardPassProbeLimit * Lotte::Material::ShProbeFloat4s),
												Kld::StorageAccess::ReadOnly } } });
	// The cascade read-out: a zeroed ladder header reads as "no cascade".
	const bool hasCascade = cascadeLadder_ != 0 && cascadeLadderBytes_ != 0
		&& cascadeIntervals_ != 0 && cascadeIntervalBytes_ != 0;
	commands.push({ Kld::Opcode::BindStorageBuffer,
			{ .opBindStorageBuffer = { 8,
				hasCascade ? cascadeIntervals_ : cascadeIntervalFallback_.id(), 0,
				hasCascade ? cascadeIntervalBytes_
					   : static_cast<std::uint32_t>(sizeof(glm::fvec4)),
				Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
			{ .opBindStorageBuffer = { 7,
				hasCascade ? cascadeLadder_ : cascadeLadderFallback_.id(), 0,
				hasCascade ? cascadeLadderBytes_
					   : static_cast<std::uint32_t>(sizeof(glm::fvec4) * 3u
									* (ForwardPassCascadeMaxLevels + 1u)),
				Kld::StorageAccess::ReadOnly } } });
	if (morphing_) {
		const Kld::HandleId buffer = morphBuffer_ != 0 ? morphBuffer_ : morphFallback_.id();
		const std::uint32_t bytes = morphBuffer_ != 0 ? morphBytes_
			: static_cast<std::uint32_t>(sizeof(glm::fvec4));
		commands.push({ Kld::Opcode::BindStorageBuffer,
			{ .opBindStorageBuffer = { 6, buffer, 0, bytes, Kld::StorageAccess::ReadOnly } } });
	}
	if (instanced_) {
		// `recordDrawInstanced` takes the count from `range.instanceCount`, validated above.
		recordDrawInstanced(commands, mesh, range, 0);
	} else {
		Lotte::Gfx::recordDraw(commands, mesh, range);
	}
	// `pass` records `EndRenderPass` here, after the draw and before the caller's next command.
}

namespace {

struct PreparedDrawItem {
	MeshView mesh {};
	MeshDrawRange range {};
	MaterialTextureHandles textures {};
	Kld::HandleId pipelineId = 0u;
	std::uint32_t surfaceOffset = 0u;
	std::uint32_t matSurfaceOffset = 0u;
	std::uint32_t morphOffset = 0u;
	bool detailNormalActive = false;
	std::array<Kld::HandleId, ForwardPassSamplerSlotLimit> samplerHandles {};
	Kld::HandleId instanceBuffer = 0u;
	std::uint32_t instanceCount = 0u;
	Kld::HandleId morphBuffer = 0u;
	std::uint32_t morphBytes = 0u;
};

struct BatchBindContext {
	Kld::HandleId frameBuffer = 0u;
	Kld::HandleId lightsBuffer = 0u;
	Kld::HandleId objectBuffer = 0u;
	Kld::HandleId surfaceBuffer = 0u;
	Kld::HandleId materialSurfaceBuffer = 0u;
	Kld::HandleId morphUniformBuffer = 0u;
	std::array<Kld::HandleId, 3> shadows {};
	Kld::HandleId depthFallback = 0u;
	Kld::HandleId spotShadow = 0u;
	Kld::HandleId shadowSampler = 0u;
	Kld::HandleId environment = 0u;
	Kld::HandleId environmentSampler = 0u;
	Kld::HandleId irradiance = 0u;
	Kld::HandleId prefiltered = 0u;
	Kld::HandleId brdfLut = 0u;
	Kld::HandleId pointShadowAtlas = 0u;
	Kld::HandleId clusterTex = 0u;
	Kld::HandleId paletteFallback = 0u;
	Kld::HandleId instanceFallback = 0u;
	Kld::HandleId clusterCounts = 0u;
	Kld::HandleId clusterIndices = 0u;
	Kld::HandleId ltcTableBuffer = 0u;
	std::uint32_t ltcTableBytes = 0u;
	Kld::HandleId probeBuffer = 0u;
	std::uint32_t probeBytes = 0u;
	Kld::HandleId cascadeIntervals = 0u;
	std::uint32_t cascadeIntervalBytes = 0u;
	Kld::HandleId cascadeLadder = 0u;
	std::uint32_t cascadeLadderBytes = 0u;
	Kld::HandleId baseWhiteId = 0u;
	Kld::HandleId whiteId = 0u;
	Kld::HandleId flatNormalId = 0u;
	Kld::HandleId blackId = 0u;
	Kld::HandleId halfGrayId = 0u;
	Kld::HandleId anisotropyId = 0u;
	bool instanced = false;
	bool morphing = false;
};

constexpr std::uint32_t kBatchSurfaceStride = 256u;
constexpr std::uint32_t kBatchMatSurfaceStride = 1024u; // >= sizeof(MaterialSurfaceUniforms) (880)
constexpr std::uint32_t kBatchMorphStride = 256u;
static_assert(sizeof(Material::SurfaceConstants) <= kBatchSurfaceStride, "SurfaceConstants exceeds stride");
static_assert(sizeof(MaterialSurfaceUniforms) <= kBatchMatSurfaceStride, "MaterialSurfaceUniforms exceeds stride");

void emitBatchDraws(CommandBuffer& commands, const BatchBindContext& ctx,
					std::span<const PreparedDrawItem> draws)
{
	if (draws.empty()) {
		return;
	}

	// Bind the first draw's pipeline before frame samplers so backends that resolve
	// sampler bindings against the active pipeline (OpenGL) apply them to the right units.
	Kld::HandleId lastPipeline = draws.front().pipelineId;
	commands.push({ Kld::Opcode::BindPipeline, { .opBindPipeline = { lastPipeline } } });

	// Bind frame-constant textures, samplers, UBOs, and SSBOs ONCE.
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 0u, ctx.shadows[0], Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 7u, ctx.shadows[1], Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 8u, ctx.shadows[2], Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 9u, ctx.spotShadow, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0u, ctx.shadowSampler } } });
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 10u, ctx.environment, Kld::TextureBindingType::TextureCube } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 6u, ctx.environmentSampler } } });
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 12u, ctx.irradiance, Kld::TextureBindingType::ArrayTexture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 13u, ctx.prefiltered, Kld::TextureBindingType::ArrayTexture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 14u, ctx.brdfLut, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 11u, ctx.pointShadowAtlas, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 6u, ctx.clusterTex, Kld::TextureBindingType::Texture2D } } });

	commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { 0u, ctx.frameBuffer, 0u,
											   static_cast<std::uint32_t>(sizeof(FrameUniforms)) } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { 2u, ctx.lightsBuffer, 0u,
											   static_cast<std::uint32_t>(sizeof(PunctualLightBlock)) } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { 4u, ctx.objectBuffer, 0u,
											   static_cast<std::uint32_t>(sizeof(ObjectUniforms)) } } });

	commands.push({ Kld::Opcode::BindStorageBuffer,
					{ .opBindStorageBuffer = { 0u, ctx.paletteFallback, 0u,
											   static_cast<std::uint32_t>(sizeof(glm::mat4)),
											   Kld::StorageAccess::ReadOnly } } });
	if (!ctx.instanced) {
		commands.push({ Kld::Opcode::BindStorageBuffer,
						{ .opBindStorageBuffer = { 1u, ctx.instanceFallback, 0u,
												   static_cast<std::uint32_t>(sizeof(glm::fvec4) * InstanceTexels),
												   Kld::StorageAccess::ReadOnly } } });
	}
	commands.push({ Kld::Opcode::BindStorageBuffer,
					{ .opBindStorageBuffer = { 2u, ctx.clusterCounts, 0u,
											   static_cast<std::uint32_t>(sizeof(std::uint32_t) * 16u * 8u * 24u),
											   Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
					{ .opBindStorageBuffer = { 3u, ctx.ltcTableBuffer, 0u,
											   ctx.ltcTableBytes,
											   Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
					{ .opBindStorageBuffer = { 4u, ctx.clusterIndices, 0u,
											   static_cast<std::uint32_t>(sizeof(std::uint32_t) * 16u * 8u * 24u * MaxPunctualLights),
											   Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
					{ .opBindStorageBuffer = { 5u, ctx.probeBuffer, 0u,
											   ctx.probeBytes,
											   Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
					{ .opBindStorageBuffer = { 8u, ctx.cascadeIntervals, 0u,
											   ctx.cascadeIntervalBytes,
											   Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
					{ .opBindStorageBuffer = { 7u, ctx.cascadeLadder, 0u,
											   ctx.cascadeLadderBytes,
											   Kld::StorageAccess::ReadOnly } } });

	// Differential per-draw state tracking (`lastPipeline` was bound above for frame samplers).
	bool hasMesh = false;
	MeshView lastMesh {};
	std::uint32_t lastSurfaceOffset = std::numeric_limits<std::uint32_t>::max();
	std::uint32_t lastMatSurfaceOffset = std::numeric_limits<std::uint32_t>::max();
	std::array<Kld::HandleId, 34> lastTextures {};
	std::array<Kld::HandleId, ForwardPassSamplerSlotLimit> lastSamplers {};
	Kld::HandleId lastInstanceBuffer = 0u;
	std::uint32_t lastInstanceCount = 0u;
	std::uint32_t lastMorphOffset = std::numeric_limits<std::uint32_t>::max();
	Kld::HandleId lastMorphBuffer = 0u;

	const auto bindTexIfChanged = [&](std::uint32_t slot, Kld::HandleId id) {
		if (lastTextures[slot] != id) {
			commands.push({ Kld::Opcode::BindTexture,
							{ .opBindTexture = { slot, id, Kld::TextureBindingType::Texture2D } } });
			lastTextures[slot] = id;
		}
	};

	for (const PreparedDrawItem& r : draws) {
		if (r.pipelineId != lastPipeline) {
			commands.push({ Kld::Opcode::BindPipeline, { .opBindPipeline = { r.pipelineId } } });
			lastPipeline = r.pipelineId;
		}
		if (!hasMesh
			|| lastMesh.vertexBuffer != r.mesh.vertexBuffer
			|| lastMesh.indexBuffer != r.mesh.indexBuffer
			|| lastMesh.layout != r.mesh.layout
			|| lastMesh.indexType != r.mesh.indexType) {
			Lotte::Gfx::recordBind(commands, r.mesh);
			lastMesh = r.mesh;
			hasMesh = true;
		}
		if (r.surfaceOffset != lastSurfaceOffset) {
			commands.push({ Kld::Opcode::BindUniformBuffer,
							{ .opBindUniformBuffer = { 1u, ctx.surfaceBuffer, r.surfaceOffset,
													   static_cast<std::uint32_t>(sizeof(Material::SurfaceConstants)) } } });
			lastSurfaceOffset = r.surfaceOffset;
		}
		if (r.matSurfaceOffset != lastMatSurfaceOffset) {
			commands.push({ Kld::Opcode::BindUniformBuffer,
							{ .opBindUniformBuffer = { 3u, ctx.materialSurfaceBuffer, r.matSurfaceOffset,
													   static_cast<std::uint32_t>(sizeof(MaterialSurfaceUniforms)) } } });
			lastMatSurfaceOffset = r.matSurfaceOffset;
		}

		const MaterialTextureHandles& t = r.textures;
		bindTexIfChanged(1u,  t.baseColour != 0 ? t.baseColour : ctx.baseWhiteId);
		bindTexIfChanged(2u,  t.metallicRoughness != 0 ? t.metallicRoughness : ctx.whiteId);
		bindTexIfChanged(3u,  t.normal != 0 ? t.normal : ctx.flatNormalId);
		bindTexIfChanged(4u,  t.occlusion != 0 ? t.occlusion : ctx.whiteId);
		bindTexIfChanged(5u,  t.emissive != 0 ? t.emissive : ctx.whiteId);
		bindTexIfChanged(17u, t.clearcoat != 0 ? t.clearcoat : ctx.whiteId);
		bindTexIfChanged(18u, t.clearcoatRoughness != 0 ? t.clearcoatRoughness : ctx.whiteId);
		bindTexIfChanged(19u, t.clearcoatNormal != 0 ? t.clearcoatNormal : ctx.flatNormalId);
		bindTexIfChanged(20u, t.sheenColour != 0 ? t.sheenColour : ctx.whiteId);
		bindTexIfChanged(21u, t.sheenRoughness != 0 ? t.sheenRoughness : ctx.whiteId);
		bindTexIfChanged(22u, t.transmission != 0 ? t.transmission : ctx.whiteId);
		bindTexIfChanged(23u, t.thickness != 0 ? t.thickness : ctx.whiteId);
		bindTexIfChanged(24u, t.iridescence != 0 ? t.iridescence : ctx.whiteId);
		bindTexIfChanged(25u, t.iridescenceThickness != 0 ? t.iridescenceThickness : ctx.halfGrayId);
		bindTexIfChanged(26u, t.anisotropy != 0 ? t.anisotropy : ctx.anisotropyId);
		bindTexIfChanged(27u, t.specular != 0 ? t.specular : ctx.whiteId);
		bindTexIfChanged(28u, t.specularColour != 0 ? t.specularColour : ctx.whiteId);
		bindTexIfChanged(29u, t.multiscatterColour != 0 ? t.multiscatterColour : ctx.whiteId);
		bindTexIfChanged(30u, r.detailNormalActive
			? (t.detailNormal != 0 ? t.detailNormal : ctx.flatNormalId)
			: (t.detail != 0 ? t.detail : ctx.whiteId));
		bindTexIfChanged(31u, t.macro != 0 ? t.macro : ctx.whiteId);
		bindTexIfChanged(32u, t.portal != 0 ? t.portal : ctx.whiteId);
		bindTexIfChanged(33u, t.heightMap != 0 ? t.heightMap : ctx.blackId);

		for (std::uint32_t slot = 0u; slot < ForwardPassSamplerSlotLimit; ++slot) {
			if (slot == 0u || slot == 6u) {
				continue;
			}
			const Kld::HandleId sid = r.samplerHandles[slot];
			if (lastSamplers[slot] != sid) {
				commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { slot, sid } } });
				lastSamplers[slot] = sid;
			}
		}

		if (ctx.instanced && (r.instanceBuffer != lastInstanceBuffer || r.instanceCount != lastInstanceCount)) {
			commands.push({ Kld::Opcode::BindStorageBuffer,
							{ .opBindStorageBuffer = { 1u, r.instanceBuffer, 0u,
													   static_cast<std::uint32_t>(sizeof(glm::fvec4) * InstanceTexels * r.instanceCount),
													   Kld::StorageAccess::ReadOnly } } });
			lastInstanceBuffer = r.instanceBuffer;
			lastInstanceCount = r.instanceCount;
		}
		if (ctx.morphing) {
			if (r.morphOffset != lastMorphOffset) {
				commands.push({ Kld::Opcode::BindUniformBuffer,
								{ .opBindUniformBuffer = { 5u, ctx.morphUniformBuffer, r.morphOffset,
														   static_cast<std::uint32_t>(sizeof(MorphUniforms)) } } });
				lastMorphOffset = r.morphOffset;
			}
			if (r.morphBuffer != lastMorphBuffer) {
				commands.push({ Kld::Opcode::BindStorageBuffer,
								{ .opBindStorageBuffer = { 6u, r.morphBuffer, 0u, r.morphBytes,
														   Kld::StorageAccess::ReadOnly } } });
				lastMorphBuffer = r.morphBuffer;
			}
		}
		if (ctx.instanced) {
			recordDrawInstanced(commands, r.mesh, r.range, 0u);
		} else {
			Lotte::Gfx::recordDraw(commands, r.mesh, r.range);
		}
	}
}

} // namespace

struct ForwardPass::BatchScratch {
	std::vector<PreparedDrawItem> resolved;
	std::vector<Material::SurfaceConstants> uniqueSurfaces;
	std::vector<MaterialSurfaceUniforms> uniqueMatSurfaces;
	std::vector<MorphUniforms> uniqueMorphs;
	std::vector<std::byte> graphSlabBytes;
};

struct ForwardPass::PreparedBatch::Data {
	Buffer frameBuffer;
	Buffer lightsBuffer;
	Buffer objectBuffer;
	Buffer surfaceBuffer;
	Buffer materialSurfaceBuffer;
	Buffer morphUniformBuffer;
	BatchBindContext context {};
	std::vector<PreparedDrawItem> draws;
};

ForwardPass::PreparedBatch::PreparedBatch() = default;
ForwardPass::PreparedBatch::~PreparedBatch() = default;
ForwardPass::PreparedBatch::PreparedBatch(PreparedBatch&&) noexcept = default;
ForwardPass::PreparedBatch& ForwardPass::PreparedBatch::operator=(PreparedBatch&&) noexcept = default;

bool ForwardPass::PreparedBatch::empty() const noexcept
{
	return data_ == nullptr || data_->draws.empty();
}

std::size_t ForwardPass::PreparedBatch::drawCount() const noexcept
{
	return data_ != nullptr ? data_->draws.size() : 0u;
}

ForwardPass::PreparedBatch ForwardPass::prepareBatch(
	const RenderTarget& target, const FrameUniforms& frame,
	std::span<const BatchDraw> draws,
	const std::array<Kld::HandleId, 3>& shadowDepthMaps)
{
	if (!isValid() || factory_ == nullptr || layout_ == nullptr) {
		throw std::logic_error("ForwardPass: the pass is invalid");
	}
	PreparedBatch batch;
	std::size_t drawableCount = 0u;
	for (const BatchDraw& draw : draws) {
		if (!draw.mesh.isValid() || draw.range.indexCount == 0u) {
			continue;
		}
		if (instanced_ && (draw.instanceBuffer == 0u || draw.range.instanceCount > draw.instanceCount)) {
			continue;
		}
		++drawableCount;
	}
	if (drawableCount == 0u) {
		return batch;
	}

	CommandBuffer& commands = factory_->commands();
	auto data = std::make_unique<PreparedBatch::Data>();
	BatchBindContext& ctx = data->context;
	ctx.instanced = instanced_;
	ctx.morphing = morphing_;

	for (std::size_t i = 0u; i < ctx.shadows.size(); ++i) {
		ctx.shadows[i] = shadowTexture(shadowDepthMaps[i]);
	}
	ctx.depthFallback = shadowTexture(0);
	ctx.whiteId = whiteTexture(0);
	ctx.flatNormalId = flatNormalTexture(0);
	ctx.blackId = blackTexture(0);
	ctx.baseWhiteId = baseTexture(0);
	if (!halfGrayFallback_) {
		static const std::array<std::uint8_t, 4> gray { 128u, 128u, 128u, 255u };
		halfGrayFallback_.emplace(factory_->createTexture2D(
			Kld::TextureFormat::RGBA8U, 1, 1, gray.data()));
	}
	if (!anisotropyFallback_) {
		static const std::array<std::uint8_t, 4> direction { 255u, 128u, 255u, 255u };
		anisotropyFallback_.emplace(factory_->createTexture2D(
			Kld::TextureFormat::RGBA8U, 1, 1, direction.data()));
	}
	ctx.halfGrayId = halfGrayFallback_->id();
	ctx.anisotropyId = anisotropyFallback_->id();
	ctx.spotShadow = spotShadowTexture_ != 0 ? spotShadowTexture_ : ctx.depthFallback;
	ctx.shadowSampler = shadowSampler_.id();
	ctx.environment = environmentTexture_ != 0 ? environmentTexture_ : environmentFallback_.id();
	ctx.environmentSampler = environmentSampler_.id();
	ctx.irradiance = irradianceCube_ != 0 ? irradianceCube_ : environmentArrayFallback_.id();
	ctx.prefiltered = prefilteredCube_ != 0 ? prefilteredCube_ : environmentArrayFallback_.id();
	ctx.brdfLut = brdfLut_ != 0 ? brdfLut_ : ctx.blackId;
	ctx.pointShadowAtlas = pointShadowAtlas_ != 0 ? pointShadowAtlas_ : ctx.depthFallback;
	ctx.clusterTex = clusterTexture_ != 0 ? clusterTexture_ : ctx.blackId;
	ctx.paletteFallback = paletteFallback_.id();
	ctx.instanceFallback = instanceFallback_.id();
	ctx.clusterCounts = clusterCounts_ != 0 ? clusterCounts_ : clusterCountsFallback_.id();
	ctx.clusterIndices = clusterIndices_ != 0 ? clusterIndices_ : clusterIndicesFallback_.id();
	ctx.ltcTableBuffer = ltcTableBuffer_.id();
	ctx.ltcTableBytes = static_cast<std::uint32_t>(sizeof(glm::fvec4) * ltcTableData_->size());
	const bool hasProbeBuffer = probeBuffer_ != 0 && probeBytes_ != 0;
	ctx.probeBuffer = hasProbeBuffer ? probeBuffer_ : probeFallback_.id();
	ctx.probeBytes = hasProbeBuffer
		? probeBytes_
		: static_cast<std::uint32_t>(sizeof(glm::fvec4) * ForwardPassProbeLimit * Lotte::Material::ShProbeFloat4s);
	const bool hasCascade = cascadeLadder_ != 0 && cascadeLadderBytes_ != 0
		&& cascadeIntervals_ != 0 && cascadeIntervalBytes_ != 0;
	ctx.cascadeIntervals = hasCascade ? cascadeIntervals_ : cascadeIntervalFallback_.id();
	ctx.cascadeIntervalBytes = hasCascade
		? cascadeIntervalBytes_
		: static_cast<std::uint32_t>(sizeof(glm::fvec4));
	ctx.cascadeLadder = hasCascade ? cascadeLadder_ : cascadeLadderFallback_.id();
	ctx.cascadeLadderBytes = hasCascade
		? cascadeLadderBytes_
		: static_cast<std::uint32_t>(sizeof(glm::fvec4) * 3u * (ForwardPassCascadeMaxLevels + 1u));

	// Snapshot per-batch frame, lights, and object uniforms into dedicated buffers so multiple
	// prepared batches can coexist inside one render pass without clobbering each other.
	FrameUniforms patchedFrame = frame;
	patchedFrame.probeCounts.w = hasCascade ? 1.0f : 0.0f;
	auto framePayload = std::make_shared<FrameUniforms>(patchedFrame);
	data->frameBuffer = factory_->createBuffer(
		static_cast<std::uint32_t>(sizeof(FrameUniforms)), Kld::BUFFER_USAGE_UNIFORM,
		framePayload.get(), framePayload);
	ctx.frameBuffer = data->frameBuffer.id();

	auto lightsPayload = std::make_shared<PunctualLightBlock>(lastLights_);
	data->lightsBuffer = factory_->createBuffer(
		static_cast<std::uint32_t>(sizeof(PunctualLightBlock)), Kld::BUFFER_USAGE_UNIFORM,
		lightsPayload.get(), lightsPayload);
	ctx.lightsBuffer = data->lightsBuffer.id();

	auto objectPayload = std::make_shared<ObjectUniforms>(hasObject_ ? lastObject_ : ObjectUniforms {});
	data->objectBuffer = factory_->createBuffer(
		static_cast<std::uint32_t>(sizeof(ObjectUniforms)), Kld::BUFFER_USAGE_UNIFORM,
		objectPayload.get(), objectPayload);
	ctx.objectBuffer = data->objectBuffer.id();

	data->draws.reserve(drawableCount);
	std::vector<Material::SurfaceConstants> uniqueSurfaces;
	uniqueSurfaces.reserve(64u);
	std::vector<MaterialSurfaceUniforms> uniqueMatSurfaces;
	uniqueMatSurfaces.reserve(64u);
	std::vector<MorphUniforms> uniqueMorphs;
	if (morphing_) {
		uniqueMorphs.reserve(16u);
	}
	if (!hasBatchPipelineKey_) {
		batchPipelineKey_ = pipelineKeyFor(pipeline_, &layout_->binding, 0, skinning_);
		hasBatchPipelineKey_ = true;
	}

	const Kld::HandleId defaultPipeline = borrowedPipeline_ != 0 ? borrowedPipeline_ : pipelineHandle_.id();
	const float invW = target.width() > 0 ? 1.0f / float(target.width()) : 0.0f;
	const float invH = target.height() > 0 ? 1.0f / float(target.height()) : 0.0f;
	bool hasLastPipe = false;
	Material::RenderState lastPipeState {};
	Kld::FrontFace lastPipeFrontFace = Kld::FrontFace::CounterClockwise;
	const Pipeline* lastPipeCustom = nullptr;
	MaterialPipelineCache* lastPipeCache = nullptr;
	Kld::HandleId lastPipeId = 0u;

	for (const BatchDraw& draw : draws) {
		if (!draw.mesh.isValid() || draw.range.indexCount == 0u) {
			continue;
		}
		if (instanced_ && (draw.instanceBuffer == 0u || draw.range.instanceCount > draw.instanceCount)) {
			continue;
		}
		PreparedDrawItem r;
		r.mesh = draw.mesh;
		r.range = draw.range;
		r.textures = draw.textures;
		r.instanceBuffer = draw.instanceBuffer;
		r.instanceCount = draw.instanceCount;
		if (hasLastPipe
			&& lastPipeCustom == draw.customPipeline
			&& lastPipeCache == draw.pipelineCache
			&& lastPipeFrontFace == draw.frontFace
			&& sameRenderState(lastPipeState, draw.state)) {
			r.pipelineId = lastPipeId;
		} else {
			if (draw.customPipeline != nullptr) {
				if (draw.pipelineCache != nullptr) {
					const PipelineKey customKey = pipelineKeyFor(
						*draw.customPipeline, &layout_->binding, 0, skinning_);
					r.pipelineId = draw.pipelineCache->acquireFixedWithKey(
						*factory_, "LotteForwardPassCustom", *draw.customPipeline, customKey,
						pipelineStateFor(draw.state, draw.frontFace), &layout_->binding);
				} else {
					throw std::logic_error(
						"ForwardPass::prepareBatch: BatchDraw::customPipeline requires pipelineCache");
				}
			} else {
				r.pipelineId = draw.pipelineCache != nullptr
					? draw.pipelineCache->acquireFixedWithKey(*factory_, "LotteForwardPass", pipeline_,
															  batchPipelineKey_,
															  pipelineStateFor(draw.state, draw.frontFace),
															  &layout_->binding)
					: defaultPipeline;
			}
			hasLastPipe = true;
			lastPipeCustom = draw.customPipeline;
			lastPipeCache = draw.pipelineCache;
			lastPipeFrontFace = draw.frontFace;
			lastPipeState = draw.state;
			lastPipeId = r.pipelineId;
		}

		if (!uniqueSurfaces.empty() && sameSurface(uniqueSurfaces.back(), draw.surface)) {
			r.surfaceOffset = static_cast<std::uint32_t>(uniqueSurfaces.size() - 1u) * kBatchSurfaceStride;
		} else {
			r.surfaceOffset = static_cast<std::uint32_t>(uniqueSurfaces.size()) * kBatchSurfaceStride;
			uniqueSurfaces.push_back(draw.surface);
		}

		MaterialSurfaceUniforms matSurface = draw.hasMaterialSurface
			? draw.materialSurface : MaterialSurfaceUniforms {};
		if (matSurface.portal.x > 0.5f) {
			matSurface.portal.y = invW;
			matSurface.portal.z = invH;
		}
		populateShaderFlags(matSurface, draw.textures, ssdEnabled_);
		r.detailNormalActive = matSurface.detail.w > 0.0f;
		if (!uniqueMatSurfaces.empty() && sameMaterialSurface(uniqueMatSurfaces.back(), matSurface)) {
			r.matSurfaceOffset = static_cast<std::uint32_t>(uniqueMatSurfaces.size() - 1u) * kBatchMatSurfaceStride;
		} else {
			r.matSurfaceOffset = static_cast<std::uint32_t>(uniqueMatSurfaces.size()) * kBatchMatSurfaceStride;
			uniqueMatSurfaces.push_back(matSurface);
		}

		if (morphing_) {
			MorphUniforms m {};
			if (draw.morph != nullptr && draw.morph->isValid()) {
				if (draw.morphSet != nullptr) {
					draw.morph->recordUpdateWeights(commands, *draw.morphSet);
				}
				m = draw.morph->uniforms(draw.morphVertexBase);
				r.morphBuffer = draw.morph->handle();
				r.morphBytes = draw.morph->byteSize();
			} else {
				r.morphBuffer = morphFallback_.id();
				r.morphBytes = static_cast<std::uint32_t>(sizeof(glm::fvec4));
			}
			if (!uniqueMorphs.empty() && std::memcmp(&uniqueMorphs.back(), &m, sizeof(MorphUniforms)) == 0) {
				r.morphOffset = static_cast<std::uint32_t>(uniqueMorphs.size() - 1u) * kBatchMorphStride;
			} else {
				r.morphOffset = static_cast<std::uint32_t>(uniqueMorphs.size()) * kBatchMorphStride;
				uniqueMorphs.push_back(m);
			}
		}

		for (std::uint32_t slot = 0u; slot < ForwardPassSamplerSlotLimit; ++slot) {
			if (slot == 0u || slot == 6u) {
				continue;
			}
			r.samplerHandles[slot] = samplerHandle(draw.samplers.slots[slot]);
		}
		data->draws.push_back(std::move(r));
	}

	{
		const std::uint32_t bytes = static_cast<std::uint32_t>(uniqueSurfaces.size()) * kBatchSurfaceStride;
		auto payload = std::make_shared<std::vector<std::byte>>(bytes, std::byte{ 0 });
		for (std::size_t i = 0u; i < uniqueSurfaces.size(); ++i) {
			std::memcpy(payload->data() + i * kBatchSurfaceStride, &uniqueSurfaces[i],
						sizeof(Material::SurfaceConstants));
		}
		data->surfaceBuffer = factory_->createBuffer(
			bytes, Kld::BUFFER_USAGE_UNIFORM, payload->data(), payload);
		ctx.surfaceBuffer = data->surfaceBuffer.id();
	}
	{
		const std::uint32_t bytes = static_cast<std::uint32_t>(uniqueMatSurfaces.size()) * kBatchMatSurfaceStride;
		auto payload = std::make_shared<std::vector<std::byte>>(bytes, std::byte{ 0 });
		for (std::size_t i = 0u; i < uniqueMatSurfaces.size(); ++i) {
			std::memcpy(payload->data() + i * kBatchMatSurfaceStride, &uniqueMatSurfaces[i],
						sizeof(MaterialSurfaceUniforms));
		}
		data->materialSurfaceBuffer = factory_->createBuffer(
			bytes, Kld::BUFFER_USAGE_UNIFORM, payload->data(), payload);
		ctx.materialSurfaceBuffer = data->materialSurfaceBuffer.id();
	}
	if (morphing_) {
		const std::uint32_t bytes = static_cast<std::uint32_t>(uniqueMorphs.size()) * kBatchMorphStride;
		auto payload = std::make_shared<std::vector<std::byte>>(bytes, std::byte{ 0 });
		for (std::size_t i = 0u; i < uniqueMorphs.size(); ++i) {
			std::memcpy(payload->data() + i * kBatchMorphStride, &uniqueMorphs[i], sizeof(MorphUniforms));
		}
		data->morphUniformBuffer = factory_->createBuffer(
			bytes, Kld::BUFFER_USAGE_UNIFORM, payload->data(), payload);
		ctx.morphUniformBuffer = data->morphUniformBuffer.id();
	}

	batch.data_ = std::move(data);
	return batch;
}

void ForwardPass::recordPreparedBatch(const RenderTarget& target, const PreparedBatch& batch,
									  bool setViewport)
{
	if (!isValid() || factory_ == nullptr || layout_ == nullptr) {
		throw std::logic_error("ForwardPass: the pass is invalid");
	}
	if (batch.empty()) {
		return;
	}
	CommandBuffer& commands = factory_->commands();
	if (setViewport) {
		const float height = static_cast<float>(target.height());
		const PixelRect viewport = factory_->conventions().halRect(
			PixelRect { 0.0f, 0.0f, static_cast<float>(target.width()), height }, height);
		KldOopDetail::setViewport(commands, viewport.x, viewport.y, viewport.width, viewport.height,
								  0.0f, 1.0f);
	}
	emitBatchDraws(commands, batch.data_->context, batch.data_->draws);
}

void ForwardPass::recordBatch(const RenderTarget& target, const FrameUniforms& frame,
							  std::span<const BatchDraw> draws,
							  const std::array<Kld::HandleId, 3>& shadowDepthMaps,
							  const RenderPassOptions& options)
{
	if (!isValid() || factory_ == nullptr || layout_ == nullptr) {
		throw std::logic_error("ForwardPass: the pass is invalid");
	}
	CommandBuffer& commands = factory_->commands();

	// Count drawable items first so empty batches can still honour an explicit clear.
	std::size_t drawableCount = 0u;
	for (const BatchDraw& draw : draws) {
		if (!draw.mesh.isValid() || draw.range.indexCount == 0u) {
			continue;
		}
		if (instanced_ && (draw.instanceBuffer == 0u || draw.range.instanceCount > draw.instanceCount)) {
			continue;
		}
		++drawableCount;
	}
	if (drawableCount == 0u) {
		if (options.clearColor || options.clearDepth || options.clearStencil.value_or(false)) {
			RenderPassScope clearOnly = target.beginPass(commands, options);
			(void)clearOnly;
		}
		return;
	}

	// Ensure frame-constant fallback textures exist before opening the render pass.
	BatchBindContext ctx {};
	ctx.instanced = instanced_;
	ctx.morphing = morphing_;
	for (std::size_t i = 0u; i < ctx.shadows.size(); ++i) {
		ctx.shadows[i] = shadowTexture(shadowDepthMaps[i]);
	}
	ctx.depthFallback = shadowTexture(0);
	ctx.whiteId = whiteTexture(0);
	ctx.flatNormalId = flatNormalTexture(0);
	ctx.blackId = blackTexture(0);
	ctx.baseWhiteId = baseTexture(0);
	if (!halfGrayFallback_) {
		static const std::array<std::uint8_t, 4> gray { 128u, 128u, 128u, 255u };
		halfGrayFallback_.emplace(factory_->createTexture2D(
			Kld::TextureFormat::RGBA8U, 1, 1, gray.data()));
	}
	if (!anisotropyFallback_) {
		static const std::array<std::uint8_t, 4> direction { 255u, 128u, 255u, 255u };
		anisotropyFallback_.emplace(factory_->createTexture2D(
			Kld::TextureFormat::RGBA8U, 1, 1, direction.data()));
	}
	ctx.halfGrayId = halfGrayFallback_->id();
	ctx.anisotropyId = anisotropyFallback_->id();
	ctx.spotShadow = spotShadowTexture_ != 0 ? spotShadowTexture_ : ctx.depthFallback;
	ctx.shadowSampler = shadowSampler_.id();
	ctx.environment = environmentTexture_ != 0 ? environmentTexture_ : environmentFallback_.id();
	ctx.environmentSampler = environmentSampler_.id();
	ctx.irradiance = irradianceCube_ != 0 ? irradianceCube_ : environmentArrayFallback_.id();
	ctx.prefiltered = prefilteredCube_ != 0 ? prefilteredCube_ : environmentArrayFallback_.id();
	ctx.brdfLut = brdfLut_ != 0 ? brdfLut_ : ctx.blackId;
	ctx.pointShadowAtlas = pointShadowAtlas_ != 0 ? pointShadowAtlas_ : ctx.depthFallback;
	ctx.clusterTex = clusterTexture_ != 0 ? clusterTexture_ : ctx.blackId;
	ctx.paletteFallback = paletteFallback_.id();
	ctx.instanceFallback = instanceFallback_.id();
	ctx.clusterCounts = clusterCounts_ != 0 ? clusterCounts_ : clusterCountsFallback_.id();
	ctx.clusterIndices = clusterIndices_ != 0 ? clusterIndices_ : clusterIndicesFallback_.id();
	ctx.ltcTableBuffer = ltcTableBuffer_.id();
	ctx.ltcTableBytes = static_cast<std::uint32_t>(sizeof(glm::fvec4) * ltcTableData_->size());
	const bool hasProbeBuffer = probeBuffer_ != 0 && probeBytes_ != 0;
	ctx.probeBuffer = hasProbeBuffer ? probeBuffer_ : probeFallback_.id();
	ctx.probeBytes = hasProbeBuffer
		? probeBytes_
		: static_cast<std::uint32_t>(sizeof(glm::fvec4) * ForwardPassProbeLimit * Lotte::Material::ShProbeFloat4s);
	const bool hasCascade = cascadeLadder_ != 0 && cascadeLadderBytes_ != 0
		&& cascadeIntervals_ != 0 && cascadeIntervalBytes_ != 0;
	ctx.cascadeIntervals = hasCascade ? cascadeIntervals_ : cascadeIntervalFallback_.id();
	ctx.cascadeIntervalBytes = hasCascade
		? cascadeIntervalBytes_
		: static_cast<std::uint32_t>(sizeof(glm::fvec4));
	ctx.cascadeLadder = hasCascade ? cascadeLadder_ : cascadeLadderFallback_.id();
	ctx.cascadeLadderBytes = hasCascade
		? cascadeLadderBytes_
		: static_cast<std::uint32_t>(sizeof(glm::fvec4) * 3u * (ForwardPassCascadeMaxLevels + 1u));

	// Upload frame/light/object constants into persistent buffers via UpdateBufferObject.
	FrameUniforms patchedFrame = frame;
	patchedFrame.probeCounts.w = hasCascade ? 1.0f : 0.0f;
	if (batchFrameBuffer_.id() == 0u) {
		batchFrameBuffer_ = factory_->createBuffer(
			static_cast<std::uint32_t>(sizeof(FrameUniforms)), Kld::BUFFER_USAGE_UNIFORM);
		hasBatchFrame_ = false;
	}
	if (!hasBatchFrame_ || !sameFrame(lastBatchFrame_, patchedFrame)) {
		auto framePayload = std::make_shared<FrameUniforms>(patchedFrame);
		factory_->retain(framePayload);
		commands.push({ Kld::Opcode::UpdateBufferObject,
			{ .opUpdateBufferObject = { batchFrameBuffer_.id(), 0u,
										static_cast<std::uint32_t>(sizeof(FrameUniforms)),
										framePayload.get() } } });
		lastBatchFrame_ = patchedFrame;
		hasBatchFrame_ = true;
	}
	ctx.frameBuffer = batchFrameBuffer_.id();
	if (batchLightsBuffer_.id() == 0u) {
		batchLightsBuffer_ = factory_->createBuffer(
			static_cast<std::uint32_t>(sizeof(PunctualLightBlock)), Kld::BUFFER_USAGE_UNIFORM);
		hasBatchLights_ = false;
	}
	if (!hasBatchLights_ || lastBatchLightsVersion_ != lightsVersion_) {
		auto lightsPayload = std::make_shared<PunctualLightBlock>(lastLights_);
		factory_->retain(lightsPayload);
		commands.push({ Kld::Opcode::UpdateBufferObject,
			{ .opUpdateBufferObject = { batchLightsBuffer_.id(), 0u,
										static_cast<std::uint32_t>(sizeof(PunctualLightBlock)),
										lightsPayload.get() } } });
		lastBatchLightsVersion_ = lightsVersion_;
		hasBatchLights_ = true;
	}
	ctx.lightsBuffer = batchLightsBuffer_.id();
	if (!hasObject_) {
		uploadObject(ObjectUniforms {});
	}
	ctx.objectBuffer = objectBuffer_.id();

	// Pre-resolve pipelines, samplers, morph updates, and deduplicated material uniform slabs.
	if (!batchScratch_) {
		batchScratch_ = std::make_unique<BatchScratch>();
	}
	auto& resolved = batchScratch_->resolved;
	auto& uniqueSurfaces = batchScratch_->uniqueSurfaces;
	auto& uniqueMatSurfaces = batchScratch_->uniqueMatSurfaces;
	auto& uniqueMorphs = batchScratch_->uniqueMorphs;
	resolved.clear();
	if (resolved.capacity() < drawableCount) {
		resolved.reserve(drawableCount);
	}
	uniqueSurfaces.clear();
	if (uniqueSurfaces.capacity() < 64u) {
		uniqueSurfaces.reserve(64u);
	}
	uniqueMatSurfaces.clear();
	if (uniqueMatSurfaces.capacity() < 64u) {
		uniqueMatSurfaces.reserve(64u);
	}
	uniqueMorphs.clear();
	if (morphing_ && uniqueMorphs.capacity() < 16u) {
		uniqueMorphs.reserve(16u);
	}
	// Advance the uniform slab ring so back-to-back batches never overwrite in-flight reads.
	const std::size_t ringSlot = batchRingSlot_;
	batchRingSlot_ = (batchRingSlot_ + 1u) % kBatchRingSize;
	Buffer& batchSurfaceBuffer = batchSurfaceBuffers_[ringSlot];
	std::uint32_t& batchSurfaceCapacity = batchSurfaceCapacities_[ringSlot];
	auto& batchSurfaceStaging = batchSurfaceStaging_[ringSlot];
	Buffer& batchMaterialSurfaceBuffer = batchMaterialSurfaceBuffers_[ringSlot];
	std::uint32_t& batchMaterialSurfaceCapacity = batchMaterialSurfaceCapacities_[ringSlot];
	auto& batchMaterialSurfaceStaging = batchMaterialSurfaceStaging_[ringSlot];
	Buffer& batchMorphUniformBuffer = batchMorphUniformBuffers_[ringSlot];
	std::uint32_t& batchMorphUniformCapacity = batchMorphUniformCapacities_[ringSlot];
	auto& batchMorphStaging = batchMorphStaging_[ringSlot];
	if (!hasBatchPipelineKey_) {
		batchPipelineKey_ = pipelineKeyFor(pipeline_, &layout_->binding, 0, skinning_);
		hasBatchPipelineKey_ = true;
	}

	const Kld::HandleId defaultPipeline = borrowedPipeline_ != 0 ? borrowedPipeline_ : pipelineHandle_.id();
	const float invW = target.width() > 0 ? 1.0f / float(target.width()) : 0.0f;
	const float invH = target.height() > 0 ? 1.0f / float(target.height()) : 0.0f;
	bool hasLastPipe = false;
	Material::RenderState lastPipeState {};
	Kld::FrontFace lastPipeFrontFace = Kld::FrontFace::CounterClockwise;
	const Pipeline* lastPipeCustom = nullptr;
	MaterialPipelineCache* lastPipeCache = nullptr;
	Kld::HandleId lastPipeId = 0u;

	for (const BatchDraw& draw : draws) {
		if (!draw.mesh.isValid() || draw.range.indexCount == 0u) {
			continue;
		}
		if (instanced_ && (draw.instanceBuffer == 0u || draw.range.instanceCount > draw.instanceCount)) {
			continue;
		}
		PreparedDrawItem r;
		r.mesh = draw.mesh;
		r.range = draw.range;
		r.textures = draw.textures;
		r.instanceBuffer = draw.instanceBuffer;
		r.instanceCount = draw.instanceCount;
		if (hasLastPipe
			&& lastPipeCustom == draw.customPipeline
			&& lastPipeCache == draw.pipelineCache
			&& lastPipeFrontFace == draw.frontFace
			&& sameRenderState(lastPipeState, draw.state)) {
			r.pipelineId = lastPipeId;
		} else {
			if (draw.customPipeline != nullptr) {
				if (draw.pipelineCache != nullptr) {
					const PipelineKey customKey = pipelineKeyFor(
						*draw.customPipeline, &layout_->binding, 0, skinning_);
					r.pipelineId = draw.pipelineCache->acquireFixedWithKey(
						*factory_, "LotteForwardPassCustom", *draw.customPipeline, customKey,
						pipelineStateFor(draw.state, draw.frontFace), &layout_->binding);
				} else {
					throw std::logic_error(
						"ForwardPass::recordBatch: BatchDraw::customPipeline requires pipelineCache");
				}
			} else {
				r.pipelineId = draw.pipelineCache != nullptr
					? draw.pipelineCache->acquireFixedWithKey(*factory_, "LotteForwardPass", pipeline_,
															  batchPipelineKey_,
															  pipelineStateFor(draw.state, draw.frontFace),
															  &layout_->binding)
					: defaultPipeline;
			}
			hasLastPipe = true;
			lastPipeCustom = draw.customPipeline;
			lastPipeCache = draw.pipelineCache;
			lastPipeFrontFace = draw.frontFace;
			lastPipeState = draw.state;
			lastPipeId = r.pipelineId;
		}

		if (!uniqueSurfaces.empty() && sameSurface(uniqueSurfaces.back(), draw.surface)) {
			r.surfaceOffset = static_cast<std::uint32_t>(uniqueSurfaces.size() - 1u) * kBatchSurfaceStride;
		} else {
			r.surfaceOffset = static_cast<std::uint32_t>(uniqueSurfaces.size()) * kBatchSurfaceStride;
			uniqueSurfaces.push_back(draw.surface);
		}

		MaterialSurfaceUniforms matSurface = draw.hasMaterialSurface
			? draw.materialSurface : MaterialSurfaceUniforms {};
		if (matSurface.portal.x > 0.5f) {
			matSurface.portal.y = invW;
			matSurface.portal.z = invH;
		}
		populateShaderFlags(matSurface, draw.textures, ssdEnabled_);
		r.detailNormalActive = matSurface.detail.w > 0.0f;
		if (!uniqueMatSurfaces.empty() && sameMaterialSurface(uniqueMatSurfaces.back(), matSurface)) {
			r.matSurfaceOffset = static_cast<std::uint32_t>(uniqueMatSurfaces.size() - 1u) * kBatchMatSurfaceStride;
		} else {
			r.matSurfaceOffset = static_cast<std::uint32_t>(uniqueMatSurfaces.size()) * kBatchMatSurfaceStride;
			uniqueMatSurfaces.push_back(matSurface);
		}

		if (morphing_) {
			MorphUniforms m {};
			if (draw.morph != nullptr && draw.morph->isValid()) {
				if (draw.morphSet != nullptr) {
					draw.morph->recordUpdateWeights(commands, *draw.morphSet);
				}
				m = draw.morph->uniforms(draw.morphVertexBase);
				r.morphBuffer = draw.morph->handle();
				r.morphBytes = draw.morph->byteSize();
			} else {
				r.morphBuffer = morphFallback_.id();
				r.morphBytes = static_cast<std::uint32_t>(sizeof(glm::fvec4));
			}
			if (!uniqueMorphs.empty() && std::memcmp(&uniqueMorphs.back(), &m, sizeof(MorphUniforms)) == 0) {
				r.morphOffset = static_cast<std::uint32_t>(uniqueMorphs.size() - 1u) * kBatchMorphStride;
			} else {
				r.morphOffset = static_cast<std::uint32_t>(uniqueMorphs.size()) * kBatchMorphStride;
				uniqueMorphs.push_back(m);
			}
		}

		for (std::uint32_t slot = 0u; slot < ForwardPassSamplerSlotLimit; ++slot) {
			if (slot == 0u || slot == 6u) {
				continue;
			}
			r.samplerHandles[slot] = (draw.samplers.slots[slot] == Material::defaultSampler)
				? baseSampler_.id() : samplerHandle(draw.samplers.slots[slot]);
		}
		resolved.push_back(std::move(r));
	}

	// Upload slab buffers once outside the render pass, reusing staging memory when unreferenced.
	const auto acquireStaging = [](std::shared_ptr<std::vector<std::byte>>& slot, std::uint32_t bytes) {
		if (!slot || slot.use_count() > 1) {
			slot = std::make_shared<std::vector<std::byte>>(bytes, std::byte{ 0 });
		} else if (slot->size() < bytes) {
			slot->resize(bytes, std::byte{ 0 });
		}
		return slot;
	};
	{
		const std::uint32_t bytes = static_cast<std::uint32_t>(uniqueSurfaces.size()) * kBatchSurfaceStride;
		auto payload = acquireStaging(batchSurfaceStaging, bytes);
		for (std::size_t i = 0u; i < uniqueSurfaces.size(); ++i) {
			std::memcpy(payload->data() + i * kBatchSurfaceStride, &uniqueSurfaces[i],
						sizeof(Material::SurfaceConstants));
		}
		if (batchSurfaceBuffer.id() == 0u || batchSurfaceCapacity < bytes) {
			std::uint32_t newCap = std::max<std::uint32_t>(batchSurfaceCapacity * 2u, kBatchSurfaceStride * 64u);
			while (newCap < bytes) {
				newCap *= 2u;
			}
			batchSurfaceBuffer = factory_->createBuffer(newCap, Kld::BUFFER_USAGE_UNIFORM);
			batchSurfaceCapacity = newCap;
		}
		factory_->retain(payload);
		commands.push({ Kld::Opcode::UpdateBufferObject,
			{ .opUpdateBufferObject = { batchSurfaceBuffer.id(), 0u, bytes, payload->data() } } });
		ctx.surfaceBuffer = batchSurfaceBuffer.id();
	}
	{
		const std::uint32_t bytes = static_cast<std::uint32_t>(uniqueMatSurfaces.size()) * kBatchMatSurfaceStride;
		auto payload = acquireStaging(batchMaterialSurfaceStaging, bytes);
		for (std::size_t i = 0u; i < uniqueMatSurfaces.size(); ++i) {
			std::memcpy(payload->data() + i * kBatchMatSurfaceStride, &uniqueMatSurfaces[i],
						sizeof(MaterialSurfaceUniforms));
		}
		if (batchMaterialSurfaceBuffer.id() == 0u || batchMaterialSurfaceCapacity < bytes) {
			std::uint32_t newCap = std::max<std::uint32_t>(batchMaterialSurfaceCapacity * 2u, kBatchMatSurfaceStride * 64u);
			while (newCap < bytes) {
				newCap *= 2u;
			}
			batchMaterialSurfaceBuffer = factory_->createBuffer(newCap, Kld::BUFFER_USAGE_UNIFORM);
			batchMaterialSurfaceCapacity = newCap;
		}
		factory_->retain(payload);
		commands.push({ Kld::Opcode::UpdateBufferObject,
			{ .opUpdateBufferObject = { batchMaterialSurfaceBuffer.id(), 0u, bytes, payload->data() } } });
		ctx.materialSurfaceBuffer = batchMaterialSurfaceBuffer.id();
	}
	if (morphing_) {
		const std::uint32_t bytes = static_cast<std::uint32_t>(uniqueMorphs.size()) * kBatchMorphStride;
		auto payload = acquireStaging(batchMorphStaging, bytes);
		for (std::size_t i = 0u; i < uniqueMorphs.size(); ++i) {
			std::memcpy(payload->data() + i * kBatchMorphStride, &uniqueMorphs[i], sizeof(MorphUniforms));
		}
		if (batchMorphUniformBuffer.id() == 0u || batchMorphUniformCapacity < bytes) {
			std::uint32_t newCap = std::max<std::uint32_t>(batchMorphUniformCapacity * 2u, kBatchMorphStride * 16u);
			while (newCap < bytes) {
				newCap *= 2u;
			}
			batchMorphUniformBuffer = factory_->createBuffer(newCap, Kld::BUFFER_USAGE_UNIFORM);
			batchMorphUniformCapacity = newCap;
		}
		factory_->retain(payload);
		commands.push({ Kld::Opcode::UpdateBufferObject,
			{ .opUpdateBufferObject = { batchMorphUniformBuffer.id(), 0u, bytes, payload->data() } } });
		ctx.morphUniformBuffer = batchMorphUniformBuffer.id();
	}

	// Open ONE render pass for the whole batch.
	RenderPassScope pass = target.beginPass(commands, options);
	const float height = static_cast<float>(target.height());
	const PixelRect viewport = factory_->conventions().halRect(
		PixelRect { 0.0f, 0.0f, static_cast<float>(target.width()), height }, height);
	KldOopDetail::setViewport(commands, viewport.x, viewport.y, viewport.width, viewport.height,
							  0.0f, 1.0f);
	emitBatchDraws(commands, ctx, resolved);
}

void ForwardPass::recordGraphBatch(const RenderTarget& target, const FrameUniforms& frame,
								   std::span<const GraphBatchDraw> draws,
								   const std::array<Kld::HandleId, 3>& shadowDepthMaps,
								   const RenderPassOptions& options)
{
	if (!isValid() || factory_ == nullptr || layout_ == nullptr) {
		throw std::logic_error("ForwardPass: the pass is invalid");
	}
	CommandBuffer& commands = factory_->commands();

	std::size_t drawableCount = 0u;
	for (const GraphBatchDraw& draw : draws) {
		if (!draw.mesh.isValid() || draw.range.indexCount == 0u || draw.graphMaterial == nullptr) {
			continue;
		}
		if (instanced_ && (draw.instanceBuffer == 0u || draw.range.instanceCount > draw.instanceCount)) {
			continue;
		}
		++drawableCount;
	}
	if (drawableCount == 0u) {
		if (options.clearColor || options.clearDepth || options.clearStencil.value_or(false)) {
			RenderPassScope clearOnly = target.beginPass(commands, options);
			(void)clearOnly;
		}
		return;
	}

	const std::array<Kld::HandleId, 3> shadows {
		shadowTexture(shadowDepthMaps[0]),
		shadowTexture(shadowDepthMaps[1]),
		shadowTexture(shadowDepthMaps[2]),
	};
	const Kld::HandleId whiteId = whiteTexture(0);
	const Kld::HandleId flatNormalId = flatNormalTexture(0);
	const Kld::HandleId baseWhiteId = baseTexture(0);
	const Kld::HandleId blackId = blackTexture(0);
	const Kld::HandleId envId = environmentTexture_ != 0 ? environmentTexture_ : environmentFallback_.id();
	const Kld::HandleId irrId = irradianceCube_ != 0 ? irradianceCube_ : environmentArrayFallback_.id();
	const Kld::HandleId prefId = prefilteredCube_ != 0 ? prefilteredCube_ : environmentArrayFallback_.id();
	const Kld::HandleId brdfId = brdfLut_ != 0 ? brdfLut_ : blackId;
	const Kld::HandleId clusterCountsId = clusterCounts_ != 0 ? clusterCounts_ : clusterCountsFallback_.id();
	const Kld::HandleId clusterIndicesId = clusterIndices_ != 0 ? clusterIndices_ : clusterIndicesFallback_.id();
	const Kld::HandleId shadowSmpId = shadowSampler_.id();
	const Kld::HandleId envSmpId = environmentSampler_.id();
	const Kld::HandleId baseSmpId = baseSampler_.id();

	// Upload frame constants (`b0`).
	if (batchFrameBuffer_.id() == 0u) {
		batchFrameBuffer_ = factory_->createBuffer(
			static_cast<std::uint32_t>(sizeof(FrameUniforms)), Kld::BUFFER_USAGE_UNIFORM);
		hasBatchFrame_ = false;
	}
	if (!hasBatchFrame_ || !sameFrame(lastBatchFrame_, frame)) {
		auto framePayload = std::make_shared<FrameUniforms>(frame);
		factory_->retain(framePayload);
		commands.push({ Kld::Opcode::UpdateBufferObject,
			{ .opUpdateBufferObject = { batchFrameBuffer_.id(), 0u,
										static_cast<std::uint32_t>(sizeof(FrameUniforms)),
										framePayload.get() } } });
		lastBatchFrame_ = frame;
		hasBatchFrame_ = true;
	}
	if (!hasObject_) {
		uploadObject(ObjectUniforms {});
	}

	// Upload packed punctual lights SSBO (4 vec4s per light) for clustered node-graph shaders.
	constexpr std::uint32_t kGraphLightVec4s = static_cast<std::uint32_t>(MaxPunctualLights) * 4u;
	constexpr std::uint32_t kGraphLightBytes = kGraphLightVec4s * static_cast<std::uint32_t>(sizeof(glm::fvec4));
	if (graphLightsBuffer_.id() == 0u) {
		graphLightsBuffer_ = factory_->createBuffer(kGraphLightBytes, Kld::BUFFER_USAGE_STORAGE);
		lastGraphLightsVersion_ = 0u;
	}
	if (lastGraphLightsVersion_ != lightsVersion_ || lastGraphLightsVersion_ == 0u) {
		auto packed = std::make_shared<std::vector<glm::fvec4>>(kGraphLightVec4s, glm::fvec4(0.0f));
		for (std::size_t i = 0u; i < MaxPunctualLights; ++i) {
			(*packed)[i * 4u + 0u] = lastLights_.positionRange[i];
			(*packed)[i * 4u + 1u] = lastLights_.colourIntensity[i];
			(*packed)[i * 4u + 2u] = lastLights_.directionKind[i];
			(*packed)[i * 4u + 3u] = lastLights_.cone[i];
		}
		const void* ptr = packed->data();
		factory_->retain(std::move(packed));
		commands.push({ Kld::Opcode::UpdateBufferObject,
			{ .opUpdateBufferObject = { graphLightsBuffer_.id(), 0u, kGraphLightBytes, ptr } } });
		lastGraphLightsVersion_ = std::max<std::uint64_t>(lightsVersion_, 1u);
	}

	struct PreparedGraphDraw {
		MeshView mesh {};
		MeshDrawRange range {};
		Kld::HandleId pipelineId = 0u;
		const CompiledGraphMaterial* compiled = nullptr;
		const GraphMaterialInstance* instance = nullptr;
		std::uint32_t matOffset = 0u;
		Kld::HandleId instanceBuffer = 0u;
		std::uint32_t instanceCount = 0u;
	};
	constexpr std::uint32_t kGraphMatStride = 256u;

	const std::size_t ringSlot = batchRingSlot_;
	batchRingSlot_ = (batchRingSlot_ + 1u) % kBatchRingSize;
	Buffer& matBuffer = batchGraphMatBuffers_[ringSlot];
	std::uint32_t& matCapacity = batchGraphMatCapacities_[ringSlot];
	auto& matStaging = batchGraphMatStaging_[ringSlot];

	if (!batchScratch_) {
		batchScratch_ = std::make_unique<BatchScratch>();
	}
	std::vector<PreparedGraphDraw> prepared;
	prepared.reserve(drawableCount);
	std::vector<std::byte>& slabBytes = batchScratch_->graphSlabBytes;
	slabBytes.clear();
	if (slabBytes.capacity() < drawableCount * kGraphMatStride) {
		slabBytes.reserve(drawableCount * kGraphMatStride);
	}
	std::uint32_t slabCount = 0u;

	for (const GraphBatchDraw& draw : draws) {
		if (!draw.mesh.isValid() || draw.range.indexCount == 0u || draw.graphMaterial == nullptr) {
			continue;
		}
		if (instanced_ && (draw.instanceBuffer == 0u || draw.range.instanceCount > draw.instanceCount)) {
			continue;
		}
		const auto& compiledPtr = draw.graphMaterial->compiled;
		if (!compiledPtr || !compiledPtr->ok()) {
			throw std::logic_error(
				"ForwardPass::recordGraphBatch: GraphBatchDraw::graphMaterial is invalid");
		}
		if (compiledPtr->fragmentLayout.outputAttachmentCount != 5u) {
			throw std::logic_error(
				"ForwardPass::recordGraphBatch: graph material must use ForwardOutput (5 MRTs)");
		}
		if (draw.pipelineCache == nullptr) {
			throw std::logic_error(
				"ForwardPass::recordGraphBatch: GraphBatchDraw::pipelineCache is required");
		}
		PreparedGraphDraw item;
		item.mesh = draw.mesh;
		item.range = draw.range;
		item.compiled = compiledPtr.get();
		item.instance = draw.graphMaterial;
		item.instanceBuffer = draw.instanceBuffer;
		item.instanceCount = draw.instanceCount;
		item.pipelineId = draw.pipelineCache->acquire(
			*factory_, "LotteForwardGraphMaterial", compiledPtr->pipeline,
			draw.state, draw.frontFace, compiledPtr->bindings.layout());

		const std::uint32_t matBytes = compiledPtr->fragmentLayout.materialUniformBytes;
		if (matBytes > 0u) {
			const std::vector<glm::fvec4> packed = draw.graphMaterial->packMaterialUniforms();
			const std::uint32_t copyBytes = std::min<std::uint32_t>(
				matBytes, static_cast<std::uint32_t>(packed.size() * sizeof(glm::fvec4)));
			const std::uint32_t alignedStride =
				((std::max(matBytes, kGraphMatStride) + kGraphMatStride - 1u) / kGraphMatStride)
				* kGraphMatStride;
			if (slabCount > 0u && alignedStride == kGraphMatStride && copyBytes <= kGraphMatStride) {
				const std::size_t prevOff = static_cast<std::size_t>(slabCount - 1u) * kGraphMatStride;
				if (prevOff + copyBytes <= slabBytes.size()
					&& std::memcmp(slabBytes.data() + prevOff, packed.data(), copyBytes) == 0) {
					item.matOffset = static_cast<std::uint32_t>(prevOff);
					prepared.push_back(item);
					continue;
				}
			}
			const std::size_t off = slabBytes.size();
			slabBytes.resize(off + alignedStride, std::byte{ 0 });
			if (copyBytes > 0u) {
				std::memcpy(slabBytes.data() + off, packed.data(), copyBytes);
			}
			item.matOffset = static_cast<std::uint32_t>(off);
			slabCount = static_cast<std::uint32_t>(slabBytes.size() / kGraphMatStride);
		}
		prepared.push_back(item);
	}

	if (!slabBytes.empty()) {
		const std::uint32_t bytes = static_cast<std::uint32_t>(slabBytes.size());
		if (!matStaging || matStaging.use_count() > 1) {
			matStaging = std::make_shared<std::vector<std::byte>>(slabBytes);
		} else {
			matStaging->assign(slabBytes.begin(), slabBytes.end());
		}
		if (matBuffer.id() == 0u || matCapacity < bytes) {
			std::uint32_t newCap = std::max<std::uint32_t>(matCapacity * 2u, kGraphMatStride * 64u);
			while (newCap < bytes) {
				newCap *= 2u;
			}
			matBuffer = factory_->createBuffer(newCap, Kld::BUFFER_USAGE_UNIFORM);
			matCapacity = newCap;
		}
		factory_->retain(matStaging);
		commands.push({ Kld::Opcode::UpdateBufferObject,
			{ .opUpdateBufferObject = { matBuffer.id(), 0u, bytes, matStaging->data() } } });
	}

	RenderPassScope pass = target.beginPass(commands, options);
	const float height = static_cast<float>(target.height());
	const PixelRect viewport = factory_->conventions().halRect(
		PixelRect { 0.0f, 0.0f, static_cast<float>(target.width()), height }, height);
	KldOopDetail::setViewport(commands, viewport.x, viewport.y, viewport.width, viewport.height,
							  0.0f, 1.0f);

	Kld::HandleId lastPipeline = 0u;
	bool hasMesh = false;
	MeshView lastMesh {};
	std::uint32_t lastMatOffset = std::numeric_limits<std::uint32_t>::max();
	std::array<Kld::HandleId, 34> lastTextures {};
	std::array<Kld::HandleId, 34> lastSamplers {};
	std::array<Kld::HandleId, 16> lastSsbo {};
	Kld::HandleId lastInstanceBuffer = 0u;
	std::uint32_t lastInstanceCount = 0u;

	const auto defaultTexFor = [&](std::uint32_t paramIndex) noexcept -> Kld::HandleId {
		switch (paramIndex) {
		case 0u: return shadows[0];
		case 1u: return baseWhiteId;
		case 2u: return whiteId;
		case 3u: return flatNormalId;
		case 4u: return whiteId;
		case 5u: return whiteId;
		case 10u: return envId;
		case 11u: return irrId;
		case 12u: return prefId;
		case 13u: return brdfId;
		default: return whiteId;
		}
	};
	const auto defaultSmpFor = [&](std::uint32_t paramIndex) noexcept -> Kld::HandleId {
		switch (paramIndex) {
		case 0u: return shadowSmpId;
		case 10u:
		case 11u:
		case 12u:
		case 13u: return envSmpId;
		default: return baseSmpId;
		}
	};
	const auto toKldTexType = [](Spirv::Graph::PortType t) noexcept {
		switch (t) {
		case Spirv::Graph::PortType::TextureCube:
			return Kld::TextureBindingType::TextureCube;
		case Spirv::Graph::PortType::Texture2DArray:
			return Kld::TextureBindingType::ArrayTexture2D;
		default:
			return Kld::TextureBindingType::Texture2D;
		}
	};

	for (const PreparedGraphDraw& item : prepared) {
		const auto& fragLayout = item.compiled->fragmentLayout;
		if (item.pipelineId != lastPipeline) {
			const bool firstBind = (lastPipeline == 0u);
			commands.push({ Kld::Opcode::BindPipeline, { .opBindPipeline = { item.pipelineId } } });
			lastPipeline = item.pipelineId;
			lastTextures.fill(0u);
			lastSamplers.fill(0u);
			lastSsbo.fill(0u);
			lastMatOffset = std::numeric_limits<std::uint32_t>::max();
			lastInstanceBuffer = 0u;
			lastInstanceCount = 0u;
			if (firstBind) {
				commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { 0u, batchFrameBuffer_.id(), 0u,
						static_cast<std::uint32_t>(sizeof(FrameUniforms)) } } });
				commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { 4u, objectBuffer_.id(), 0u,
						static_cast<std::uint32_t>(sizeof(ObjectUniforms)) } } });
			}
		}
		if (!hasMesh
			|| lastMesh.vertexBuffer != item.mesh.vertexBuffer
			|| lastMesh.indexBuffer != item.mesh.indexBuffer
			|| lastMesh.layout != item.mesh.layout
			|| lastMesh.indexType != item.mesh.indexType) {
			Lotte::Gfx::recordBind(commands, item.mesh);
			lastMesh = item.mesh;
			hasMesh = true;
		}
		if (fragLayout.materialUniformBytes > 0u && item.matOffset != lastMatOffset) {
			commands.push({ Kld::Opcode::BindUniformBuffer,
				{ .opBindUniformBuffer = { fragLayout.materialUniformBinding,
					matBuffer.id(), item.matOffset, fragLayout.materialUniformBytes } } });
			lastMatOffset = item.matOffset;
		}
		for (const auto& tex : fragLayout.textures) {
			const Kld::HandleId img = item.instance->textureFor(tex.paramIndex, defaultTexFor(tex.paramIndex));
			const Kld::HandleId smp = item.instance->samplerFor(tex.paramIndex, defaultSmpFor(tex.paramIndex));
			if (tex.textureBinding >= lastTextures.size() || lastTextures[tex.textureBinding] != img) {
				commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { tex.textureBinding, img, toKldTexType(tex.resourceType) } } });
				if (tex.textureBinding < lastTextures.size()) {
					lastTextures[tex.textureBinding] = img;
				}
			}
			if (tex.samplerBinding >= lastSamplers.size() || lastSamplers[tex.samplerBinding] != smp) {
				commands.push({ Kld::Opcode::BindSampler,
					{ .opBindSampler = { tex.samplerBinding, smp } } });
				if (tex.samplerBinding < lastSamplers.size()) {
					lastSamplers[tex.samplerBinding] = smp;
				}
			}
		}
		for (const auto& buf : fragLayout.storageBuffers) {
			Kld::HandleId defHandle = graphLightsBuffer_.id();
			std::uint32_t defBytes = kGraphLightBytes;
			if (buf.paramIndex == 1u) {
				defHandle = clusterCountsId;
				defBytes = static_cast<std::uint32_t>(sizeof(std::uint32_t) * 16u * 8u * 24u);
			} else if (buf.paramIndex == 2u) {
				defHandle = clusterIndicesId;
				defBytes = static_cast<std::uint32_t>(
					sizeof(std::uint32_t) * 16u * 8u * 24u * MaxPunctualLights);
			}
			const auto [h, sz] = item.instance->storageBufferFor(buf.paramIndex, defHandle, defBytes);
			if (buf.binding >= lastSsbo.size() || lastSsbo[buf.binding] != h) {
				commands.push({ Kld::Opcode::BindStorageBuffer,
					{ .opBindStorageBuffer = { buf.binding, h, 0u, sz, Kld::StorageAccess::ReadOnly } } });
				if (buf.binding < lastSsbo.size()) {
					lastSsbo[buf.binding] = h;
				}
			}
		}
		if (instanced_) {
			if (item.instanceBuffer != lastInstanceBuffer || item.instanceCount != lastInstanceCount) {
				commands.push({ Kld::Opcode::BindStorageBuffer,
					{ .opBindStorageBuffer = { 1u, item.instanceBuffer, 0u,
						static_cast<std::uint32_t>(
							sizeof(glm::fvec4) * InstanceTexels * item.instanceCount),
						Kld::StorageAccess::ReadOnly } } });
				lastInstanceBuffer = item.instanceBuffer;
				lastInstanceCount = item.instanceCount;
			}
			recordDrawInstanced(commands, item.mesh, item.range, 0u);
		} else {
			Lotte::Gfx::recordDraw(commands, item.mesh, item.range);
		}
	}
}

} // namespace Gfx
} // namespace Lotte
