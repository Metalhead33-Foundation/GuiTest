#include <Assimp/LteAssimpMaterial.hpp>
#include <assimp/material.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>

namespace Lotte {
namespace Asset {

namespace {

using Material::MaterialDescription;
using Material::TextureBinding;
using Material::TextureSlot;

/** @brief Reads one floating-point property, if present. */
bool readFloat(const aiMaterial& source, const char* key, unsigned int type, unsigned int index,
			   float& value)
{
	ai_real raw = 0.0f;
	if (aiGetMaterialFloat(&source, key, type, index, &raw) != AI_SUCCESS)
		return false;
	value = static_cast<float>(raw);
	return true;
}

/** @brief Reads one integer property, if present. */
bool readInt(const aiMaterial& source, const char* key, unsigned int type, unsigned int index,
			 int& value)
{
	return aiGetMaterialInteger(&source, key, type, index, &value) == AI_SUCCESS;
}

/** @brief Reads one boolean property, if present. */
bool readBool(const aiMaterial& source, const char* key, unsigned int type, unsigned int index,
			  bool& value)
{
	int raw = 0;
	if (!readInt(source, key, type, index, raw))
		return false;
	value = raw != 0;
	return true;
}

/**
 * @brief Reads a colour property (three or four float components).
 * @param components Receives the components; at least three are required.
 * @return True when the property was present and had at least three components.
 */
bool readColour(const aiMaterial& source, const char* key, unsigned int type, unsigned int index,
				std::array<float, 4>& components)
{
	ai_real values[4] { 0.0f, 0.0f, 0.0f, 0.0f };
	unsigned int count = 4;
	if (aiGetMaterialFloatArray(&source, key, type, index, values, &count) != AI_SUCCESS
		|| count < 3)
		return false;
	for (std::size_t component = 0; component < 4; ++component)
		components[component] = component < count ? static_cast<float>(values[component]) : 1.0f;
	return true;
}

/** @brief Reads a float array property of @p Capacity values. */
template <std::size_t Capacity>
bool readFloats(const aiMaterial& source, const char* key, unsigned int type, unsigned int index,
				std::array<float, Capacity>& values)
{
	std::array<ai_real, Capacity> raw {};
	unsigned int count = static_cast<unsigned int>(Capacity);
	if (aiGetMaterialFloatArray(&source, key, type, index, raw.data(), &count) != AI_SUCCESS
		|| count < Capacity)
		return false;
	for (std::size_t component = 0; component < Capacity; ++component)
		values[component] = static_cast<float>(raw[component]);
	return true;
}

/** @brief Maps Assimp's shading modes onto the core shading vocabulary. */
Material::ShadingModel shadingModelFrom(int mode, Material::ShadingModel fallback)
{
	switch (static_cast<aiShadingMode>(mode)) {
	case aiShadingMode_Flat:
		return Material::ShadingModel::Flat;
	case aiShadingMode_Gouraud:
		return Material::ShadingModel::Gouraud;
	case aiShadingMode_Phong:
		return Material::ShadingModel::Phong;
	case aiShadingMode_Blinn:
		return Material::ShadingModel::Blinn;
	case aiShadingMode_Toon:
		return Material::ShadingModel::Toon;
	case aiShadingMode_OrenNayar:
		return Material::ShadingModel::OrenNayar;
	case aiShadingMode_Minnaert:
		return Material::ShadingModel::Minnaert;
	case aiShadingMode_CookTorrance:
		return Material::ShadingModel::CookTorrance;
	case aiShadingMode_NoShading:
		return Material::ShadingModel::Unlit;
	case aiShadingMode_Fresnel:
		return Material::ShadingModel::Fresnel;
	case aiShadingMode_PBR_BRDF:
		return Material::ShadingModel::Pbr;
	default:
		return fallback;
	}
}

/** @brief Maps an Assimp texture operation onto the core operation enum. */
Material::TextureOp textureOpFrom(int op)
{
	switch (static_cast<aiTextureOp>(op)) {
	case aiTextureOp_Add:
		return Material::TextureOp::Add;
	case aiTextureOp_Subtract:
		return Material::TextureOp::Subtract;
	case aiTextureOp_Divide:
		return Material::TextureOp::Divide;
	case aiTextureOp_SmoothAdd:
		return Material::TextureOp::SmoothAdd;
	case aiTextureOp_SignedAdd:
		return Material::TextureOp::SignedAdd;
	case aiTextureOp_Multiply:
	default:
		return Material::TextureOp::Multiply;
	}
}

/** @brief Maps an Assimp mapping mode onto the core mapping enum. */
Material::TextureMapping textureMappingFrom(int mapping)
{
	switch (static_cast<aiTextureMapping>(mapping)) {
	case aiTextureMapping_SPHERE:
		return Material::TextureMapping::Sphere;
	case aiTextureMapping_CYLINDER:
		return Material::TextureMapping::Cylinder;
	case aiTextureMapping_BOX:
		return Material::TextureMapping::Box;
	case aiTextureMapping_PLANE:
		return Material::TextureMapping::Plane;
	case aiTextureMapping_OTHER:
		return Material::TextureMapping::Other;
	case aiTextureMapping_UV:
	default:
		return Material::TextureMapping::Uv;
	}
}

/** @brief Maps an Assimp wrapping mode onto a Kaldi sampler wrapping mode. */
Kld::SamplerWrapping wrappingFrom(int mode)
{
	switch (static_cast<aiTextureMapMode>(mode)) {
	case aiTextureMapMode_Clamp:
		return Kld::SamplerWrapping::CLAMP_TO_EDGE;
	case aiTextureMapMode_Decal:
		return Kld::SamplerWrapping::CLAMP_TO_BORDER;
	case aiTextureMapMode_Mirror:
		return Kld::SamplerWrapping::MIRRORED_REPEAT;
	case aiTextureMapMode_Wrap:
	default:
		return Kld::SamplerWrapping::REPEAT;
	}
}

/** @brief Maps Assimp texture flags onto the core bitmask. */
Material::TextureFlags textureFlagsFrom(unsigned int flags)
{
	Material::TextureFlags result = 0;
	if ((flags & aiTextureFlags_Invert) != 0)
		result |= Material::textureFlag(Material::TextureFlag::Invert);
	if ((flags & aiTextureFlags_UseAlpha) != 0)
		result |= Material::textureFlag(Material::TextureFlag::UseAlpha);
	if ((flags & aiTextureFlags_IgnoreAlpha) != 0)
		result |= Material::textureFlag(Material::TextureFlag::IgnoreAlpha);
	return result;
}
/**
 * @brief Maps an Assimp texture type (and stack index) onto a core texture slot.
 * @return False when the type has no core slot (only @c aiTextureType_NONE).
 */
bool textureSlotFrom(aiTextureType type, unsigned int stack, TextureSlot& slot)
{
	switch (type) {
	case aiTextureType_NONE:
		return false;
	case aiTextureType_DIFFUSE:
	case aiTextureType_BASE_COLOR:
#ifdef MH_ASSIMP_HAS_EXTENDED_TEXTURE_TYPES
	case aiTextureType_MAYA_BASE:
#endif
		slot = TextureSlot::BaseColour;
		return true;
	case aiTextureType_SPECULAR:
#ifdef MH_ASSIMP_HAS_EXTENDED_TEXTURE_TYPES
	case aiTextureType_MAYA_SPECULAR:
	case aiTextureType_MAYA_SPECULAR_COLOR:
#endif
		slot = TextureSlot::SpecularColour;
		return true;
	case aiTextureType_AMBIENT:
		slot = TextureSlot::Ambient;
		return true;
	case aiTextureType_EMISSIVE:
	case aiTextureType_EMISSION_COLOR:
		slot = TextureSlot::Emissive;
		return true;
	case aiTextureType_HEIGHT:
		slot = TextureSlot::HeightMap;
		return true;
	case aiTextureType_NORMALS:
	case aiTextureType_NORMAL_CAMERA:
		slot = TextureSlot::Normal;
		return true;
	case aiTextureType_SHININESS:
		slot = TextureSlot::Shininess;
		return true;
	case aiTextureType_OPACITY:
		slot = TextureSlot::Opacity;
		return true;
	case aiTextureType_DISPLACEMENT:
		slot = TextureSlot::Displacement;
		return true;
	case aiTextureType_LIGHTMAP:
		slot = TextureSlot::Lightmap;
		return true;
	case aiTextureType_REFLECTION:
		slot = TextureSlot::Reflection;
		return true;
	case aiTextureType_METALNESS:
	case aiTextureType_DIFFUSE_ROUGHNESS:
#ifdef MH_ASSIMP_HAS_EXTENDED_TEXTURE_TYPES
	case aiTextureType_GLTF_METALLIC_ROUGHNESS:
	case aiTextureType_MAYA_SPECULAR_ROUGHNESS:
#endif
		slot = TextureSlot::MetallicRoughness;
		return true;
	case aiTextureType_AMBIENT_OCCLUSION:
		slot = TextureSlot::Occlusion;
		return true;
	case aiTextureType_SHEEN:
		slot = stack == 1 ? TextureSlot::SheenRoughness : TextureSlot::SheenColour;
		return true;
	case aiTextureType_CLEARCOAT:
		if (stack == 1)
			slot = TextureSlot::ClearcoatRoughness;
		else if (stack == 2)
			slot = TextureSlot::ClearcoatNormal;
		else
			slot = TextureSlot::Clearcoat;
		return true;
	case aiTextureType_TRANSMISSION:
		slot = stack == 1 ? TextureSlot::Thickness : TextureSlot::Transmission;
		return true;
#ifdef MH_ASSIMP_HAS_EXTENDED_TEXTURE_TYPES
	case aiTextureType_ANISOTROPY:
		slot = TextureSlot::Anisotropy;
		return true;
#endif
	case aiTextureType_UNKNOWN:
	default:
		slot = TextureSlot::Unknown;
		return true;
	}
}

/** @brief Returns the index of a path in the returned table, appending it when new. */
std::uint32_t addTexturePath(std::vector<std::string>& paths, const std::string& path)
{
	for (std::size_t index = 0; index < paths.size(); ++index) {
		if (paths[index] == path)
			return static_cast<std::uint32_t>(index);
	}
	paths.push_back(path);
	return static_cast<std::uint32_t>(paths.size() - 1);
}

/** @brief Reads one texture stack layer's metadata into a binding. */
bool readTextureLayer(const aiMaterial& source, aiTextureType type, unsigned int stack,
					  const std::string& path, TextureBinding& binding)
{
	if (path.empty())
		return false;
	binding.stack = stack;

	int value = 0;
	if (readInt(source, AI_MATKEY_UVWSRC(type, stack), value) && value >= 0)
		binding.texCoord = static_cast<std::uint32_t>(value);

	float blend = 1.0f;
	if (readFloat(source, AI_MATKEY_TEXBLEND(type, stack), blend))
		binding.factor = blend;

	if (readInt(source, AI_MATKEY_TEXOP(type, stack), value))
		binding.op = textureOpFrom(value);
	if (readInt(source, AI_MATKEY_MAPPING(type, stack), value))
		binding.mapping = textureMappingFrom(value);

	std::array<float, 3> axis { 0.0f, 1.0f, 0.0f };
	if (readFloats<3>(source, AI_MATKEY_TEXMAP_AXIS(type, stack), axis))
		binding.mappingAxis = glm::vec3(axis[0], axis[1], axis[2]);

	int flags = 0;
	if (readInt(source, AI_MATKEY_TEXFLAGS(type, stack), flags))
		binding.flags = textureFlagsFrom(static_cast<unsigned int>(flags));

	std::array<float, 5> transform { 0.0f, 0.0f, 1.0f, 1.0f, 0.0f };
	if (readFloats<5>(source, AI_MATKEY_UVTRANSFORM(type, stack), transform)) {
		binding.transform.enabled = true;
		binding.transform.offset = glm::vec2(transform[0], transform[1]);
		binding.transform.scale = glm::vec2(transform[2], transform[3]);
		binding.transform.rotation = transform[4];
	}

	int mapU = 0;
	int mapV = 0;
	const bool hasU = readInt(source, AI_MATKEY_MAPPINGMODE_U(type, stack), mapU);
	const bool hasV = readInt(source, AI_MATKEY_MAPPINGMODE_V(type, stack), mapV);
	if (hasU || hasV) {
		Material::SamplerDescription sampler;
		sampler.wrapS = hasU ? wrappingFrom(mapU) : Kld::SamplerWrapping::REPEAT;
		sampler.wrapT = hasV ? wrappingFrom(mapV) : Kld::SamplerWrapping::REPEAT;
		binding.sampler = sampler;
	}
	return true;
}

} // namespace

AssimpMaterialData importAssimpMaterial(const aiMaterial& source)
{
	AssimpMaterialData result;
	MaterialDescription& material = result.material;
	// Assimp's legacy defaults: a dielectric material with black diffuse/specular/ambient, no
	// emission, opacity 1, shininess 0, shininess strength 1, refractivity 1 and Gouraud shading.
	material.baseColourFactor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
	material.metallicFactor = 0.0f;
	material.roughnessFactor = 1.0f;
	material.ior = 1.0f;
	material.shadingModel = Material::ShadingModel::Gouraud;

	aiString name;
	if (aiGetMaterialString(&source, AI_MATKEY_NAME, &name) == AI_SUCCESS)
		material.name = name.C_Str();

	std::array<float, 4> colour { 0.0f, 0.0f, 0.0f, 1.0f };
	if (readColour(source, AI_MATKEY_COLOR_DIFFUSE, colour))
		material.baseColourFactor
			= glm::vec4(colour[0], colour[1], colour[2], material.baseColourFactor.a);
	if (readColour(source, AI_MATKEY_COLOR_SPECULAR, colour))
		material.specularColour = glm::vec3(colour[0], colour[1], colour[2]);
	if (readColour(source, AI_MATKEY_COLOR_AMBIENT, colour))
		material.ambientColour = glm::vec3(colour[0], colour[1], colour[2]);
	if (readColour(source, AI_MATKEY_COLOR_EMISSIVE, colour))
		material.emissiveFactor = glm::vec3(colour[0], colour[1], colour[2]);
	if (readColour(source, AI_MATKEY_COLOR_TRANSPARENT, colour))
		material.transparentColour = glm::vec3(colour[0], colour[1], colour[2]);
	if (readColour(source, AI_MATKEY_COLOR_REFLECTIVE, colour))
		material.reflectiveColour = glm::vec3(colour[0], colour[1], colour[2]);

	float value = 0.0f;
	if (readFloat(source, AI_MATKEY_REFLECTIVITY, value))
		material.reflectivity = value;
	if (readFloat(source, AI_MATKEY_SHININESS, value))
		material.shininess = value;
	if (readFloat(source, AI_MATKEY_SHININESS_STRENGTH, value))
		material.shininessStrength = value;
	if (readFloat(source, AI_MATKEY_REFRACTI, value))
		material.ior = value;
	bool hasPbrRoughness = false;

	float opacity = 1.0f;
	const bool hasOpacity = readFloat(source, AI_MATKEY_OPACITY, opacity);
	if (hasOpacity)
		material.baseColourFactor.a = opacity;

	// Optional modern Assimp PBR properties. They are not part of the legacy table, but when an
	// importer supplies them the bridge should keep them rather than throwing them away.
	if (readColour(source, AI_MATKEY_BASE_COLOR, colour))
		material.baseColourFactor = glm::vec4(colour[0], colour[1], colour[2], colour[3]);
	if (readFloat(source, AI_MATKEY_METALLIC_FACTOR, value))
		material.metallicFactor = value;
	if (readFloat(source, AI_MATKEY_ROUGHNESS_FACTOR, value)) {
		material.roughnessFactor = value;
		hasPbrRoughness = true;
	} else if (readFloat(source, AI_MATKEY_GLOSSINESS_FACTOR, value)) {
		material.roughnessFactor = std::clamp(1.0f - value, 0.0f, 1.0f);
		hasPbrRoughness = true;
	}
	if (readFloat(source, AI_MATKEY_SPECULAR_FACTOR, value))
		material.specularFactor = value;
	if (readColour(source, AI_MATKEY_SHEEN_COLOR_FACTOR, colour))
		material.sheenColourFactor = glm::vec3(colour[0], colour[1], colour[2]);
	if (readFloat(source, AI_MATKEY_SHEEN_ROUGHNESS_FACTOR, value))
		material.sheenRoughness = value;
	if (readFloat(source, AI_MATKEY_CLEARCOAT_FACTOR, value))
		material.clearcoatFactor = value;
	if (readFloat(source, AI_MATKEY_CLEARCOAT_ROUGHNESS_FACTOR, value))
		material.clearcoatRoughness = value;
	if (readFloat(source, AI_MATKEY_TRANSMISSION_FACTOR, value))
		material.transmissionFactor = value;
	if (readFloat(source, AI_MATKEY_VOLUME_THICKNESS_FACTOR, value))
		material.thicknessFactor = value;
	if (readFloat(source, AI_MATKEY_VOLUME_ATTENUATION_DISTANCE, value))
		material.attenuationDistance = value;
	if (readColour(source, AI_MATKEY_VOLUME_ATTENUATION_COLOR, colour))
		material.attenuationColour = glm::vec3(colour[0], colour[1], colour[2]);
	if (readFloat(source, AI_MATKEY_EMISSIVE_INTENSITY, value))
		material.emissiveStrength = value;
	if (readFloat(source, AI_MATKEY_ANISOTROPY_FACTOR, value))
		material.anisotropyStrength = std::abs(value);
#ifdef AI_MATKEY_ANISOTROPY_ROTATION
	if (readFloat(source, AI_MATKEY_ANISOTROPY_ROTATION, value))
		material.anisotropyRotation = value;
#endif
	// A legacy Phong exponent has no PBR equivalent; derive perceptual roughness only when no
	// explicit PBR roughness/glossiness was supplied, while keeping the authored shininess intact.
	if (!hasPbrRoughness && material.shininess > 0.0f)
		material.roughnessFactor = std::clamp(std::sqrt(2.0f / (material.shininess + 2.0f)), 0.0f, 1.0f);



	// Resolved state and shading model. The legacy defaults are explicit because
	// MaterialDescription's defaults are glTF's (unlit false, back culling, opaque, no blend).
	Material::RenderState state;
	bool twoSided = false;
	if (readBool(source, AI_MATKEY_TWOSIDED, twoSided))
		material.doubleSided = twoSided;
	state.cull = material.doubleSided ? Kld::CullMode::NoCulling : Kld::CullMode::Back;

	bool wireframe = false;
	if (readBool(source, AI_MATKEY_ENABLE_WIREFRAME, wireframe))
		state.wireframe = wireframe;

	int shading = static_cast<int>(aiShadingMode_Gouraud);
	if (readInt(source, AI_MATKEY_SHADING_MODEL, shading))
		material.shadingModel = shadingModelFrom(shading, Material::ShadingModel::Gouraud);
	if (material.shadingModel == Material::ShadingModel::Unlit) {
		material.unlit = true;
		material.surfaceFlags |= Material::surfaceFlag(Material::SurfaceFlag::NoLighting);
	}

	int blendMode = static_cast<int>(aiBlendMode_Default);
	const bool hasBlend = readInt(source, AI_MATKEY_BLEND_FUNC, blendMode);
	const bool additive = hasBlend && blendMode == static_cast<int>(aiBlendMode_Additive);
	if (additive || opacity < 1.0f) {
		material.alphaMode = Material::AlphaMode::Blend;
		state.blend = Material::blendStateFor(additive ? Material::BlendPreset::Additive
														: Material::BlendPreset::Alpha);
		state.depth.writeEnabled = false;
		state.queue = Material::RenderQueue::Transparent;
	}
	material.state = state;

	// Texture stacks. Every aiTextureType from 1 through AI_TEXTURE_TYPE_MAX is visited; stack 0
	// fills the slot's primary binding and later stacks (or a colliding type mapping to the same
	// slot) go into textureLayers, each preserving its Assimp metadata.
	for (int rawType = 1; rawType <= static_cast<int>(AI_TEXTURE_TYPE_MAX); ++rawType) {
		const auto type = static_cast<aiTextureType>(rawType);
		const unsigned int count = aiGetMaterialTextureCount(&source, type);
		for (unsigned int stack = 0; stack < count; ++stack) {
			aiString path;
			if (aiGetMaterialString(&source, AI_MATKEY_TEXTURE(type, stack), &path) != AI_SUCCESS)
				continue;
			TextureSlot slot {};
			if (!textureSlotFrom(type, stack, slot))
				continue;
			TextureBinding binding;
			if (!readTextureLayer(source, type, stack, path.C_Str(), binding))
				continue;
			binding.texture = addTexturePath(result.texturePaths, path.C_Str());
			const auto slotIndex = static_cast<std::size_t>(slot);
			if (!material.textures[slotIndex].isBound())
				material.textures[slotIndex] = binding;
			else
				material.textureLayers.push_back({ slot, binding });
		}
	}

	Material::MaterialStage stage;
	stage.texture = material.textures[static_cast<std::size_t>(TextureSlot::BaseColour)];
	material.stages.push_back(stage);
	return result;
}

} // namespace Asset
} // namespace Lotte
