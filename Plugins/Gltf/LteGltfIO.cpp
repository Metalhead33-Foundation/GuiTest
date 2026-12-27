#include <Gltf/LteGltfIO.hpp>
#include <Euphemy/Io/EuphFile.hpp>
#include <fastgltf/core.hpp>
#include <fastgltf/parser.hpp>
#include <fastgltf/types.hpp>
#include <nlohmann/json.hpp>
#include <simdjson.h>
#include <glm/gtc/quaternion.hpp>
#include <array>
#include <charconv>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>

namespace Lotte {
namespace Asset {

namespace {

/**
 * @brief Parses `major.minor` out of a version string.
 * @param text Version text, as written in `asset.version`.
 * @return The parsed version; `{0, 0}` when @p text is not a version.
 */
GltfVersion parseVersionString(std::string_view text)
{
	GltfVersion version;
	std::size_t index = 0;
	std::uint32_t* targets[] { &version.major, &version.minor };
	for (std::uint32_t* target : targets) {
		std::uint32_t value = 0;
		std::size_t digits = 0;
		while (index < text.size() && text[index] >= '0' && text[index] <= '9') {
			value = value * 10 + static_cast<std::uint32_t>(text[index] - '0');
			++index;
			++digits;
		}
		if (digits == 0)
			break;
		*target = value;
		if (index < text.size() && text[index] == '.')
			++index;
		else
			break;
	}
	return version;
}

/**
 * @brief Finds the JSON string that `asset.version` holds.
 * @param json Document text.
 * @return The version text, or an empty view when it cannot be found.
 *
 * A thirty-line scan rather than a JSON parse: the question is one string in a document
 * this library is not allowed to parse with its own parser, and fastgltf has not been
 * handed the bytes yet when the version decides whether it should be.
 */
std::string_view findAssetVersionText(std::string_view json)
{
	std::size_t position = json.find("\"asset\"");
	if (position == std::string_view::npos)
		return {};
	position = json.find("\"version\"", position);
	if (position == std::string_view::npos)
		return {};
	position = json.find(':', position);
	if (position == std::string_view::npos)
		return {};
	const std::size_t quote = json.find('"', position);
	if (quote == std::string_view::npos)
		return {};
	const std::size_t end = json.find('"', quote + 1);
	if (end == std::string_view::npos)
		return {};
	return json.substr(quote + 1, end - quote - 1);
}

/**
 * @brief Extracts the JSON chunk of a GLB container.
 * @param bytes Container bytes.
 * @return The JSON text, or an empty view when @p bytes is not a GLB.
 */
std::string_view glbJsonChunk(std::span<const std::byte> bytes)
{
	if (bytes.size() < 20)
		return {};
	if (std::memcmp(bytes.data(), "glTF", 4) != 0)
		return {};
	std::uint32_t chunkLength = 0;
	std::uint32_t chunkType = 0;
	std::memcpy(&chunkLength, bytes.data() + 12, 4);
	std::memcpy(&chunkType, bytes.data() + 16, 4);
	if (chunkType != 0x4E4F534A) // 'JSON' little endian
		return {};
	const std::size_t available = bytes.size() - 20;
	return { reinterpret_cast<const char*>(bytes.data() + 20), std::min<std::size_t>(chunkLength, available) };
}

/**
 * @brief Converts one accessor element shape.
 * @param shape fastgltf shape.
 * @return Lotte's shape.
 */
AccessorShape shapeFrom(fastgltf::AccessorType shape)
{
	switch (shape) {
	case fastgltf::AccessorType::Vec2:
		return AccessorShape::Vec2;
	case fastgltf::AccessorType::Vec3:
		return AccessorShape::Vec3;
	case fastgltf::AccessorType::Vec4:
		return AccessorShape::Vec4;
	case fastgltf::AccessorType::Mat2:
		return AccessorShape::Mat2;
	case fastgltf::AccessorType::Mat3:
		return AccessorShape::Mat3;
	case fastgltf::AccessorType::Mat4:
		return AccessorShape::Mat4;
	case fastgltf::AccessorType::Scalar:
	case fastgltf::AccessorType::Invalid:
	default:
		return AccessorShape::Scalar;
	}
}

/**
 * @brief Converts one accessor component type.
 * @param component fastgltf component type.
 * @return Lotte's component type.
 */
AccessorComponent componentFrom(fastgltf::ComponentType component)
{
	switch (component) {
	case fastgltf::ComponentType::Byte:
		return AccessorComponent::Int8;
	case fastgltf::ComponentType::UnsignedByte:
		return AccessorComponent::Uint8;
	case fastgltf::ComponentType::Short:
		return AccessorComponent::Int16;
	case fastgltf::ComponentType::UnsignedShort:
		return AccessorComponent::Uint16;
	case fastgltf::ComponentType::UnsignedInt:
		return AccessorComponent::Uint32;
	case fastgltf::ComponentType::Float:
	default:
		return AccessorComponent::Float;
	}
}

/**
 * @brief Converts one primitive topology.
 * @param type fastgltf topology.
 * @return Lotte's topology.
 */
PrimitiveTopology topologyFrom(fastgltf::PrimitiveType type)
{
	switch (type) {
	case fastgltf::PrimitiveType::Points:
		return PrimitiveTopology::Points;
	case fastgltf::PrimitiveType::Lines:
		return PrimitiveTopology::Lines;
	case fastgltf::PrimitiveType::LineLoop:
		return PrimitiveTopology::LineLoop;
	case fastgltf::PrimitiveType::LineStrip:
		return PrimitiveTopology::LineStrip;
	case fastgltf::PrimitiveType::TriangleStrip:
		return PrimitiveTopology::TriangleStrip;
	case fastgltf::PrimitiveType::TriangleFan:
		return PrimitiveTopology::TriangleFan;
	case fastgltf::PrimitiveType::Triangles:
	default:
		return PrimitiveTopology::Triangles;
	}
}

/**
 * @brief Converts one alpha mode.
 * @param mode fastgltf alpha mode.
 * @return Lotte's alpha mode.
 */
Material::AlphaMode alphaModeFrom(fastgltf::AlphaMode mode)
{
	switch (mode) {
	case fastgltf::AlphaMode::Mask:
		return Material::AlphaMode::Mask;
	case fastgltf::AlphaMode::Blend:
		return Material::AlphaMode::Blend;
	case fastgltf::AlphaMode::Opaque:
	default:
		return Material::AlphaMode::Opaque;
	}
}

} // namespace

namespace {

/**
 * @brief Converts one sampler.
 * @param sampler fastgltf sampler.
 * @return Lotte's sampler description.
 *
 * glTF declares magnification and minification filters separately while Kaldi's
 * @ref Kld::SamplerFiltering carries one combined mode. The minification filter wins when
 * both are present because it is the one that names mip behaviour; a document that only
 * sets magnification keeps linear or nearest filtering without mipmaps, which is what the
 * author asked for.
 */
Material::SamplerDescription samplerFrom(const fastgltf::Sampler& sampler)
{
	Material::SamplerDescription description;
	const auto wrap = [](fastgltf::Wrap mode) {
		switch (mode) {
		case fastgltf::Wrap::ClampToEdge:
			return Kld::SamplerWrapping::CLAMP_TO_EDGE;
		case fastgltf::Wrap::MirroredRepeat:
			return Kld::SamplerWrapping::MIRRORED_REPEAT;
		case fastgltf::Wrap::Repeat:
		default:
			return Kld::SamplerWrapping::REPEAT;
		}
	};
	description.wrapS = wrap(sampler.wrapS);
	description.wrapT = wrap(sampler.wrapT);
	description.wrapR = Kld::SamplerWrapping::REPEAT;

	const auto filter = [](fastgltf::Filter mode) {
		switch (mode) {
		case fastgltf::Filter::Nearest:
			return Kld::SamplerFiltering::NEAREST;
		case fastgltf::Filter::Linear:
			return Kld::SamplerFiltering::LINEAR;
		case fastgltf::Filter::NearestMipMapNearest:
			return Kld::SamplerFiltering::NEAREST_MIPMAP_NEAREST;
		case fastgltf::Filter::LinearMipMapNearest:
			return Kld::SamplerFiltering::LINEAR_MIPMAP_NEAREST;
		case fastgltf::Filter::NearestMipMapLinear:
			return Kld::SamplerFiltering::NEAREST_MIPMAP_LINEAR;
		case fastgltf::Filter::LinearMipMapLinear:
		default:
			return Kld::SamplerFiltering::LINEAR_MIPMAP_LINEAR;
		}
	};
	if (sampler.minFilter) {
		description.filtering = filter(*sampler.minFilter);
	} else if (sampler.magFilter) {
		description.filtering = filter(*sampler.magFilter);
	}
	return description;
}

/**
 * @brief Copies one glTF texture reference into a binding.
 * @param binding Binding to fill.
 * @param info glTF texture reference.
 */
void fillBinding(Material::TextureBinding& binding, const fastgltf::TextureInfo& info)
{
	binding.texture = static_cast<std::uint32_t>(info.textureIndex);
	binding.texCoord = static_cast<std::uint32_t>(info.texCoordIndex);
	if (!info.transform)
		return;
	binding.transform.enabled = true;
	binding.transform.offset = glm::vec2(info.transform->uvOffset[0], info.transform->uvOffset[1]);
	binding.transform.scale = glm::vec2(info.transform->uvScale[0], info.transform->uvScale[1]);
	binding.transform.rotation = info.transform->rotation;
	if (info.transform->texCoordIndex)
		binding.texCoord = static_cast<std::uint32_t>(*info.transform->texCoordIndex);
}

/**
 * @brief Copies a float component triple out of a fastgltf vector.
 * @tparam Count Number of components.
 * @tparam Vector fastgltf vector type.
 * @param source fastgltf vector.
 * @return The components, in declaration order.
 */
template <std::size_t Count, typename Vector>
std::array<float, Count> componentsOf(const Vector& source)
{
	std::array<float, Count> components {};
	for (std::size_t index = 0; index < Count; ++index)
		components[index] = static_cast<float>(source[index]);
	return components;
}

/**
 * @brief Converts one material into the unified model.
 * @param source fastgltf material.
 * @return The converted material.
 *
 * The conversion is the *definition* of how a glTF material becomes Lotte state:
 *
 * | glTF | Lotte |
 * |---|---|
 * | `alphaMode` | @ref Material::AlphaMode; `mask` enables the alpha test, `blend` enables alpha blending |
 * | `alphaCutoff` | @ref Material::AlphaTestState::reference |
 * | `doubleSided` | @ref Kld::CullMode::NoCulling |
 * | `pbrMetallicRoughness` | base colour, metalness, roughness and their two textures |
 * | `normalTexture.scale`, `occlusionTexture.strength` | @ref Material::TextureBinding::factor |
 * | `emissiveFactor`, `KHR_materials_emissive_strength` | @ref Material::MaterialDescription::emissiveFactor and `emissiveStrength` |
 * | `KHR_materials_unlit` | @ref Material::MaterialDescription::unlit |
 * | `KHR_materials_pbrSpecularGlossiness` | approximated: diffuse becomes base colour, glossiness becomes `1 - roughness`, metalness becomes `0` |
 *
 * The specular-glossiness approximation is recorded rather than hidden: the extension is
 * archived, and a document that still uses it loses only the specular tint.
 */
Material::MaterialDescription convertMaterial(const fastgltf::Material& source)
{
	Material::MaterialDescription material;
	material.name = source.name;
	material.alphaMode = alphaModeFrom(source.alphaMode);
	material.alphaCutoff = static_cast<float>(source.alphaCutoff);
	material.doubleSided = source.doubleSided;
	material.unlit = source.unlit;

	const auto baseColour = componentsOf<4>(source.pbrData.baseColorFactor);
	material.baseColourFactor = glm::vec4(baseColour[0], baseColour[1], baseColour[2], baseColour[3]);
	material.metallicFactor = static_cast<float>(source.pbrData.metallicFactor);
	material.roughnessFactor = static_cast<float>(source.pbrData.roughnessFactor);
	const auto emissive = componentsOf<3>(source.emissiveFactor);
	material.emissiveFactor = glm::vec3(emissive[0], emissive[1], emissive[2]);
	material.emissiveStrength = static_cast<float>(source.emissiveStrength);

	const auto slotIndex = [](Material::TextureSlot slot) {
		return static_cast<std::size_t>(slot);
	};
	if (source.pbrData.baseColorTexture)
		fillBinding(material.textures[slotIndex(Material::TextureSlot::BaseColour)],
					*source.pbrData.baseColorTexture);
	if (source.pbrData.metallicRoughnessTexture)
		fillBinding(material.textures[slotIndex(Material::TextureSlot::MetallicRoughness)],
					*source.pbrData.metallicRoughnessTexture);
	if (source.normalTexture) {
		auto& binding = material.textures[slotIndex(Material::TextureSlot::Normal)];
		fillBinding(binding, *source.normalTexture);
		binding.factor = static_cast<float>(source.normalTexture->scale);
		material.normalScale = binding.factor;
	}
	if (source.occlusionTexture) {
		auto& binding = material.textures[slotIndex(Material::TextureSlot::Occlusion)];
		fillBinding(binding, *source.occlusionTexture);
		binding.factor = static_cast<float>(source.occlusionTexture->strength);
		material.occlusionStrength = binding.factor;
	}
	if (source.emissiveTexture)
		fillBinding(material.textures[slotIndex(Material::TextureSlot::Emissive)],
					*source.emissiveTexture);

	material.ior = static_cast<float>(source.ior);
	material.dispersion = static_cast<float>(source.dispersion);
	if (source.clearcoat) {
		material.clearcoatFactor = static_cast<float>(source.clearcoat->clearcoatFactor);
		material.clearcoatRoughness =
			static_cast<float>(source.clearcoat->clearcoatRoughnessFactor);
		if (source.clearcoat->clearcoatTexture)
			fillBinding(material.textures[slotIndex(Material::TextureSlot::Clearcoat)],
						*source.clearcoat->clearcoatTexture);
		if (source.clearcoat->clearcoatRoughnessTexture)
			fillBinding(material.textures[slotIndex(Material::TextureSlot::ClearcoatRoughness)],
						*source.clearcoat->clearcoatRoughnessTexture);
		if (source.clearcoat->clearcoatNormalTexture) {
			auto& binding = material.textures[slotIndex(Material::TextureSlot::ClearcoatNormal)];
			fillBinding(binding, *source.clearcoat->clearcoatNormalTexture);
			binding.factor = static_cast<float>(source.clearcoat->clearcoatNormalTexture->scale);
			material.clearcoatNormalScale = binding.factor;
		}
	}
	if (source.sheen) {
		const auto sheen = componentsOf<3>(source.sheen->sheenColorFactor);
		material.sheenColourFactor = glm::vec3(sheen[0], sheen[1], sheen[2]);
		material.sheenRoughness = static_cast<float>(source.sheen->sheenRoughnessFactor);
		if (source.sheen->sheenColorTexture)
			fillBinding(material.textures[slotIndex(Material::TextureSlot::SheenColour)],
						*source.sheen->sheenColorTexture);
		if (source.sheen->sheenRoughnessTexture)
			fillBinding(material.textures[slotIndex(Material::TextureSlot::SheenRoughness)],
						*source.sheen->sheenRoughnessTexture);
	}
	if (source.transmission) {
		material.transmissionFactor =
			static_cast<float>(source.transmission->transmissionFactor);
		if (source.transmission->transmissionTexture)
			fillBinding(material.textures[slotIndex(Material::TextureSlot::Transmission)],
						*source.transmission->transmissionTexture);
	}
	if (source.volume) {
		material.thicknessFactor = static_cast<float>(source.volume->thicknessFactor);
		material.attenuationDistance =
			static_cast<float>(source.volume->attenuationDistance);
		const auto attenuation = componentsOf<3>(source.volume->attenuationColor);
		material.attenuationColour =
			glm::vec3(attenuation[0], attenuation[1], attenuation[2]);
		if (source.volume->thicknessTexture)
			fillBinding(material.textures[slotIndex(Material::TextureSlot::Thickness)],
						*source.volume->thicknessTexture);
	}
	if (source.iridescence) {
		material.iridescenceFactor =
			static_cast<float>(source.iridescence->iridescenceFactor);
		material.iridescenceIor =
			static_cast<float>(source.iridescence->iridescenceIor);
		material.iridescenceThicknessMinimum =
			static_cast<float>(source.iridescence->iridescenceThicknessMinimum);
		material.iridescenceThicknessMaximum =
			static_cast<float>(source.iridescence->iridescenceThicknessMaximum);
		if (source.iridescence->iridescenceTexture)
			fillBinding(material.textures[slotIndex(Material::TextureSlot::Iridescence)],
						*source.iridescence->iridescenceTexture);
		if (source.iridescence->iridescenceThicknessTexture)
			fillBinding(material.textures[slotIndex(Material::TextureSlot::IridescenceThickness)],
						*source.iridescence->iridescenceThicknessTexture);
	}
	if (source.anisotropy) {
		material.anisotropyStrength =
			static_cast<float>(source.anisotropy->anisotropyStrength);
		material.anisotropyRotation =
			static_cast<float>(source.anisotropy->anisotropyRotation);
		if (source.anisotropy->anisotropyTexture)
			fillBinding(material.textures[slotIndex(Material::TextureSlot::Anisotropy)],
						*source.anisotropy->anisotropyTexture);
	}
	if (source.specular) {
		material.specularFactor =
			static_cast<float>(source.specular->specularFactor);
		const auto colour = componentsOf<3>(source.specular->specularColorFactor);
		material.specularColourFactor = glm::vec3(colour[0], colour[1], colour[2]);
		if (source.specular->specularTexture)
			fillBinding(material.textures[slotIndex(Material::TextureSlot::Specular)],
						*source.specular->specularTexture);
		if (source.specular->specularColorTexture)
			fillBinding(material.textures[slotIndex(Material::TextureSlot::SpecularColour)],
						*source.specular->specularColorTexture);
	}

	if (source.specularGlossiness) {
		const auto diffuse = componentsOf<4>(source.specularGlossiness->diffuseFactor);
		material.baseColourFactor
			= glm::vec4(diffuse[0], diffuse[1], diffuse[2], diffuse[3]);
		material.metallicFactor = 0.0f;
		material.roughnessFactor
			= 1.0f - static_cast<float>(source.specularGlossiness->glossinessFactor);
		if (source.specularGlossiness->diffuseTexture)
			fillBinding(material.textures[slotIndex(Material::TextureSlot::BaseColour)],
						*source.specularGlossiness->diffuseTexture);
	}

	material.state = Material::resolveRenderState(material.alphaMode, material.doubleSided,
												  material.alphaCutoff);
	Material::MaterialStage stage;
	stage.texture = material.textures[slotIndex(Material::TextureSlot::BaseColour)];
	material.stages.push_back(stage);
	return material;
}

/**
 * @brief Classifies one glTF attribute name.
 * @param name Attribute name, for example `TEXCOORD_1`.
 * @param stream Receives the semantic and the set index.
 *
 * glTF attribute names are the one place where a string is unavoidable: the format itself
 * spells them `POSITION`, `TEXCOORD_0` and so on. Converting them here means the rest of
 * the tree sees @ref VertexSemantic and never a name, and an unknown name stays a string in
 * @ref VertexStream::name rather than being silently dropped.
 */
void classifyAttribute(const std::string& name, VertexStream& stream)
{
	const auto withSet = [&](std::string_view prefix, VertexSemantic semantic) {
		if (name.size() <= prefix.size() + 1 || name[prefix.size()] != '_')
			return false;
		if (name.compare(0, prefix.size(), prefix) != 0)
			return false;
		int set = 0;
		const char* begin = name.data() + prefix.size() + 1;
		const char* end = name.data() + name.size();
		const auto result = std::from_chars(begin, end, set);
		if (result.ec != std::errc {} || result.ptr != end || set < 0)
			return false;
		stream.semantic = semantic;
		stream.set = static_cast<std::uint32_t>(set);
		return true;
	};

	stream.name.clear();
	stream.set = 0;
	if (name == "POSITION") {
		stream.semantic = VertexSemantic::Position;
	} else if (name == "NORMAL") {
		stream.semantic = VertexSemantic::Normal;
	} else if (name == "TANGENT") {
		stream.semantic = VertexSemantic::Tangent;
	} else if (withSet("TEXCOORD", VertexSemantic::TexCoord)
			   || withSet("COLOR", VertexSemantic::Colour)
			   || withSet("JOINTS", VertexSemantic::Joints)
			   || withSet("WEIGHTS", VertexSemantic::Weights)) {
		// The set-indexed forms are handled inside withSet.
	} else {
		stream.semantic = VertexSemantic::Custom;
		stream.name = name;
	}
}

/**
 * @brief Converts one accessor's metadata.
 * @param source fastgltf accessor.
 * @return Lotte's accessor metadata.
 */
GltfAccessor accessorFrom(const fastgltf::Accessor& source)
{
	GltfAccessor accessor;
	accessor.shape = shapeFrom(source.type);
	accessor.component = componentFrom(source.componentType);
	accessor.count = static_cast<std::uint32_t>(source.count);
	accessor.normalized = source.normalized;
	accessor.byteOffset = source.byteOffset;
	accessor.bufferView = source.bufferViewIndex
		? static_cast<std::uint32_t>(*source.bufferViewIndex)
		: Material::NoIndex;

	if (source.min && source.max && source.min->size() >= 3 && source.max->size() >= 3) {
		const auto read = [](const fastgltf::AccessorBoundsArray& bounds, glm::vec3& target) {
			if (bounds.isType<double>()) {
				for (std::size_t index = 0; index < 3; ++index)
					target[static_cast<glm::length_t>(index)]
						= static_cast<float>(bounds.get<double>(index));
				return true;
			}
			if (bounds.isType<std::int64_t>()) {
				for (std::size_t index = 0; index < 3; ++index)
					target[static_cast<glm::length_t>(index)]
						= static_cast<float>(bounds.get<std::int64_t>(index));
				return true;
			}
			return false;
		};
		if (read(*source.min, accessor.minimum) && read(*source.max, accessor.maximum))
			accessor.hasBounds = true;
	}
	return accessor;
}

/**
 * @brief Spells one MIME type the way `image.mimeType` would.
 * @param type fastgltf MIME type.
 * @return The MIME string, empty for @ref fastgltf::MimeType::None.
 */
std::string mimeTypeName(fastgltf::MimeType type)
{
	switch (type) {
	case fastgltf::MimeType::JPEG:
		return "image/jpeg";
	case fastgltf::MimeType::PNG:
		return "image/png";
	case fastgltf::MimeType::KTX2:
		return "image/ktx2";
	case fastgltf::MimeType::DDS:
		return "image/vnd-ms.dds";
	case fastgltf::MimeType::WEBP:
		return "image/webp";
	case fastgltf::MimeType::AVIF:
		return "image/avif";
	case fastgltf::MimeType::GltfBuffer:
	case fastgltf::MimeType::OctetStream:
		return "application/octet-stream";
	case fastgltf::MimeType::None:
	default:
		return {};
	}
}

/**
 * @brief Converts one image reference.
 * @param source fastgltf image.
 * @return Lotte's image reference.
 *
 * Bytes are never copied. An image inside a buffer view is reachable through
 * @ref GltfImage::bufferView, an external one through @ref GltfImage::uri, and an image
 * that arrived in a data URI is reported as @ref GltfImageSource::Uri with an empty URI,
 * because its decoded bytes live only as long as fastgltf's document.
 */
GltfImage convertImage(const fastgltf::Image& source)
{
	GltfImage image;
	image.name = source.name;
	if (const auto* bufferView = std::get_if<fastgltf::sources::BufferView>(&source.data)) {
		image.source = GltfImageSource::BufferView;
		image.bufferView = static_cast<std::uint32_t>(bufferView->bufferViewIndex);
		image.mimeType = mimeTypeName(bufferView->mimeType);
	} else if (const auto* uri = std::get_if<fastgltf::sources::URI>(&source.data)) {
		image.source = GltfImageSource::File;
		image.uri = std::string(uri->uri->string());
		image.mimeType = mimeTypeName(uri->mimeType);
	} else if (const auto* array = std::get_if<fastgltf::sources::Array>(&source.data)) {
		image.source = GltfImageSource::Uri;
		image.mimeType = mimeTypeName(array->mimeType);
	} else if (const auto* vector = std::get_if<fastgltf::sources::Vector>(&source.data)) {
		image.source = GltfImageSource::Uri;
		image.mimeType = mimeTypeName(vector->mimeType);
	} else if (const auto* view = std::get_if<fastgltf::sources::ByteView>(&source.data)) {
		image.source = GltfImageSource::Uri;
		image.mimeType = mimeTypeName(view->mimeType);
	}
	return image;
}

/**
 * @brief Converts one texture reference.
 * @param source fastgltf texture.
 * @return Lotte's texture reference.
 */
GltfTexture convertTexture(const fastgltf::Texture& source)
{
	GltfTexture texture;
	texture.name = source.name;
	if (source.imageIndex)
		texture.image = static_cast<std::uint32_t>(*source.imageIndex);
	if (source.samplerIndex)
		texture.sampler = static_cast<std::uint32_t>(*source.samplerIndex);
	return texture;
}

/**
 * @brief Converts one primitive.
 * @param source fastgltf primitive.
 * @return Lotte's primitive.
 */
GltfPrimitive convertPrimitive(const fastgltf::Primitive& source)
{
	GltfPrimitive primitive;
	primitive.topology = topologyFrom(source.type);
	if (source.materialIndex)
		primitive.material = static_cast<std::uint32_t>(*source.materialIndex);
	if (source.indicesAccessor)
		primitive.indices = static_cast<std::uint32_t>(*source.indicesAccessor);
	for (const fastgltf::Attribute& attribute : source.attributes) {
		VertexStream stream;
		classifyAttribute(attribute.name, stream);
		stream.accessor = static_cast<std::uint32_t>(attribute.accessorIndex);
		primitive.attributes.push_back(std::move(stream));
	}
	for (const auto& target : source.targets) {
		GltfMorphTarget converted;
		for (const fastgltf::Attribute& attribute : target) {
			VertexStream stream;
			classifyAttribute(attribute.name, stream);
			stream.accessor = static_cast<std::uint32_t>(attribute.accessorIndex);
			converted.attributes.push_back(std::move(stream));
		}
		primitive.targets.push_back(std::move(converted));
	}
	return primitive;
}

/**
 * @brief Converts one camera.
 * @param source fastgltf camera.
 * @return Lotte's camera.
 */
GltfCamera convertCamera(const fastgltf::Camera& source)
{
	GltfCamera camera;
	camera.name = source.name;
	if (const auto* perspective = std::get_if<fastgltf::Camera::Perspective>(&source.camera)) {
		camera.kind = CameraKind::Perspective;
		camera.yfov = static_cast<float>(perspective->yfov);
		camera.aspectRatio
			= perspective->aspectRatio ? static_cast<float>(*perspective->aspectRatio) : 0.0f;
		camera.znear = static_cast<float>(perspective->znear);
		camera.zfar = perspective->zfar ? static_cast<float>(*perspective->zfar) : 0.0f;
	} else if (const auto* orthographic
			   = std::get_if<fastgltf::Camera::Orthographic>(&source.camera)) {
		camera.kind = CameraKind::Orthographic;
		camera.xmag = static_cast<float>(orthographic->xmag);
		camera.ymag = static_cast<float>(orthographic->ymag);
		camera.znear = static_cast<float>(orthographic->znear);
		camera.zfar = static_cast<float>(orthographic->zfar);
	}
	return camera;
}

/**
 * @brief Copies a fastgltf matrix into a GLM matrix.
 * @param source fastgltf column-major matrix.
 * @return The same matrix.
 */
glm::mat4 toGlm(const fastgltf::math::nmat4x4& source)
{
	glm::mat4 result(1.0f);
	for (std::size_t column = 0; column < 4; ++column) {
		for (std::size_t row = 0; row < 4; ++row)
			result[static_cast<glm::length_t>(column)][static_cast<glm::length_t>(row)]
				= static_cast<float>(source[column][row]);
	}
	return result;
}

/**
 * @brief Converts one scene graph node.
 * @param source fastgltf node.
 * @return Lotte's node.
 *
 * glTF allows either TRS components or one 4x4 matrix per node. The matrix form is
 * decomposed into translation, rotation and scale here, because the renderer wants TRS: a
 * scene graph that carries both forms would force every consumer to handle two cases.
 */
/**
 * @brief Converts one `KHR_lights_punctual` light.
 * @param source fastgltf light.
 * @return Lotte's light record.
 */
GltfLight convertLight(const fastgltf::Light& source)
{
	GltfLight light;
	light.name = source.name;
	light.kind = source.type == fastgltf::LightType::Directional ? GltfLightKind::Directional
		: source.type == fastgltf::LightType::Spot ? GltfLightKind::Spot
		: GltfLightKind::Point;
	const auto colour = componentsOf<3>(source.color);
	light.colour = glm::vec3(colour[0], colour[1], colour[2]);
	light.intensity = static_cast<float>(source.intensity);
	if (source.range)
		light.range = static_cast<float>(*source.range);
	if (source.innerConeAngle)
		light.innerConeRadians = static_cast<float>(*source.innerConeAngle);
	if (source.outerConeAngle)
		light.outerConeRadians = static_cast<float>(*source.outerConeAngle);
	return light;
}

GltfNode convertNode(const fastgltf::Node& source)
{
	GltfNode node;
	node.name = source.name;
	if (const auto* trs = std::get_if<fastgltf::TRS>(&source.transform)) {
		node.translation = glm::vec3(static_cast<float>(trs->translation[0]),
									 static_cast<float>(trs->translation[1]),
									 static_cast<float>(trs->translation[2]));
		node.rotation = glm::quat(static_cast<float>(trs->rotation[3]),
								  static_cast<float>(trs->rotation[0]),
								  static_cast<float>(trs->rotation[1]),
								  static_cast<float>(trs->rotation[2]));
		node.scale = glm::vec3(static_cast<float>(trs->scale[0]),
							   static_cast<float>(trs->scale[1]),
							   static_cast<float>(trs->scale[2]));
	} else if (const auto* matrix = std::get_if<fastgltf::math::nmat4x4>(&source.transform)) {
		// Decomposed by hand rather than with GLM's `gtx/matrix_decompose`, which is an
		// experimental extension: this tree does not define GLM_ENABLE_EXPERIMENTAL and
		// should not start to for one call. Columns give the basis, their lengths the
		// scale, and the orthonormalised basis the rotation.
		const glm::mat4 local = toGlm(*matrix);
		node.translation = glm::vec3(local[3]);
		glm::vec3 basis0(local[0]);
		glm::vec3 basis1(local[1]);
		glm::vec3 basis2(local[2]);
		float scaleX = glm::length(basis0);
		float scaleY = glm::length(basis1);
		float scaleZ = glm::length(basis2);
		if (scaleX > 0.0f)
			basis0 /= scaleX;
		if (scaleY > 0.0f)
			basis1 /= scaleY;
		if (scaleZ > 0.0f)
			basis2 /= scaleZ;
		// A mirrored basis has a negative determinant; keep the mirror in the scale so the
		// rotation stays a rotation.
		if (glm::dot(basis0, glm::cross(basis1, basis2)) < 0.0f) {
			scaleX = -scaleX;
			basis0 = -basis0;
		}
		node.scale = glm::vec3(scaleX, scaleY, scaleZ);
		node.rotation = glm::quat_cast(glm::mat3(basis0, basis1, basis2));
	}
	for (const std::size_t child : source.children)
		node.children.push_back(static_cast<std::uint32_t>(child));
	if (source.meshIndex)
		node.mesh = static_cast<std::uint32_t>(*source.meshIndex);
	if (source.cameraIndex)
		node.camera = static_cast<std::uint32_t>(*source.cameraIndex);
	if (source.lightIndex)
		node.light = static_cast<std::uint32_t>(*source.lightIndex);
	if (source.skinIndex)
		node.skin = static_cast<std::uint32_t>(*source.skinIndex);
	node.instanced = !source.instancingAttributes.empty();
	for (const fastgltf::Attribute& attribute : source.instancingAttributes) {
		const std::uint32_t accessor = static_cast<std::uint32_t>(attribute.accessorIndex);
		if (attribute.name == "TRANSLATION")
			node.instancing.translation = accessor;
		else if (attribute.name == "ROTATION")
			node.instancing.rotation = accessor;
		else if (attribute.name == "SCALE")
			node.instancing.scale = accessor;
	}
	return node;
}

/**
 * @brief Converts one skin.
 * @param source fastgltf skin.
 * @return Lotte's skin.
 */
GltfSkin convertSkin(const fastgltf::Skin& source)
{
	GltfSkin skin;
	skin.name = source.name;
	for (const std::size_t joint : source.joints)
		skin.joints.push_back(static_cast<std::uint32_t>(joint));
	if (source.skeleton)
		skin.skeleton = static_cast<std::uint32_t>(*source.skeleton);
	if (source.inverseBindMatrices)
		skin.inverseBindMatrices = static_cast<std::uint32_t>(*source.inverseBindMatrices);
	return skin;
}

/**
 * @brief Records one object's `extras` text while fastgltf parses the document.
 * @param extras The object's `extras` JSON, as the document spelled it.
 * @param objectIndex Index of the object within its category.
 * @param objectType The object's category.
 * @param userPointer The `std::map<std::size_t, std::string>` the import fills.
 *
 * Only meshes are collected: `mesh.extras.targetNames` is the one extras field the engine
 * reads (the morph target names, see @ref GltfMorphTarget::name).
 */
[[maybe_unused]] void collectMeshExtrasText(std::string_view extras, std::size_t objectIndex,
											fastgltf::Category objectType, void* userPointer)
{
	if (objectType != fastgltf::Category::Meshes || userPointer == nullptr)
		return;
	static_cast<std::map<std::size_t, std::string>*>(userPointer)->operator[](objectIndex)
		= std::string(extras);
}

[[maybe_unused]] void collectMeshExtrasDom(simdjson::dom::object* extras, std::size_t objectIndex,
										   fastgltf::Category objectType, void* userPointer)
{
	if (objectType != fastgltf::Category::Meshes || userPointer == nullptr || extras == nullptr)
		return;
	std::ostringstream stream;
	stream << *extras;
	static_cast<std::map<std::size_t, std::string>*>(userPointer)->operator[](objectIndex)
		= stream.str();
}

/**
 * @brief Reads `targetNames` out of a mesh's `extras` JSON.
 * @param extras The `extras` text the parser callback received.
 * @return The names, in target order; empty when the object carries none or is malformed.
 *
 * Every glTF exporter spells a morph target's name the same way: `mesh.extras.targetNames`,
 * the array parallel to the mesh's targets. fastgltf does not decode `extras`, so the
 * importer parses this one array with the JSON reader it already links.
 */
std::vector<std::string> targetNamesFromExtras(std::string_view extras)
{
	std::vector<std::string> names;
	const nlohmann::json parsed = nlohmann::json::parse(extras, nullptr, false);
	if (parsed.is_discarded() || !parsed.is_object())
		return names;
	const auto found = parsed.find("targetNames");
	if (found == parsed.end() || !found->is_array())
		return names;
	for (const nlohmann::json& entry : *found) {
		if (entry.is_string())
			names.push_back(entry.get<std::string>());
	}
	return names;
}

/**
 * @brief Converts a parsed fastgltf document into Lotte's asset.
 * @param source Parsed document.
 * @param nameHint Asset name to prefer when the document has none.
 * @param meshExtras Mesh index to the `extras` text the parser callback collected.
 * @return The converted asset.
 */
GltfAsset buildAsset(const fastgltf::Asset& source, std::string_view nameHint,
				     const std::map<std::size_t, std::string>& meshExtras)
{
	GltfAsset asset;
	asset.generator = source.assetInfo.generator;
	asset.name = nameHint.empty() ? asset.generator : std::string(nameHint);
	if (asset.name.empty())
		asset.name = "gltf";
	asset.extensionsUsed = source.extensionsUsed;

	for (const fastgltf::Sampler& sampler : source.samplers)
		asset.samplers.push_back(samplerFrom(sampler));
	for (const fastgltf::Texture& texture : source.textures)
		asset.textures.push_back(convertTexture(texture));
	for (const fastgltf::Image& image : source.images)
		asset.images.push_back(convertImage(image));
	for (const fastgltf::Material& material : source.materials)
		asset.materials.push_back(convertMaterial(material));
	for (const fastgltf::Accessor& accessor : source.accessors)
		asset.accessors.push_back(accessorFrom(accessor));

	for (const fastgltf::BufferView& view : source.bufferViews) {
		GltfBufferView converted;
		converted.buffer = static_cast<std::uint32_t>(view.bufferIndex);
		converted.byteOffset = view.byteOffset;
		converted.byteLength = view.byteLength;
		if (view.byteStride) {
			converted.byteStride = static_cast<std::uint32_t>(*view.byteStride);
			converted.hasByteStride = true;
		}
		asset.bufferViews.push_back(converted);
	}
	// Buffer bytes are retained only when the loader already had them (GLB chunks and data
	// URIs); an external .bin that was not requested stays an empty entry, which is what
	// GltfAsset::hasBuffers reports. The mesh builder needs the bytes, the material importer
	// never did.
	for (const fastgltf::Buffer& buffer : source.buffers) {
		std::vector<std::byte> bytes;
		if (const auto* array = std::get_if<fastgltf::sources::Array>(&buffer.data)) {
			bytes.assign(array->bytes.begin(), array->bytes.end());
		} else if (const auto* view = std::get_if<fastgltf::sources::ByteView>(&buffer.data)) {
			bytes.assign(view->bytes.begin(), view->bytes.end());
		} else if (const auto* vector = std::get_if<fastgltf::sources::Vector>(&buffer.data)) {
			bytes = vector->bytes;
		}
		asset.buffers.push_back(std::move(bytes));
	}

	// glTF gives every texture its own sampler, and so does this model: each binding takes
	// the sampler of *its own* texture. The material-wide override stays unset here - it is
	// the opt-in a hand-written multi-texture material uses, not something an importer
	// should invent.
	for (Material::MaterialDescription& material : asset.materials) {
		for (Material::TextureBinding& binding : material.textures) {
			if (!binding.isBound() || binding.texture >= asset.textures.size())
				continue;
			const std::uint32_t sampler = asset.textures[binding.texture].sampler;
			if (sampler != Material::NoIndex && sampler < asset.samplers.size())
				binding.sampler = asset.samplers[sampler];
		}
		// Stage 0 mirrors the base-colour binding, so it takes the resolved sampler too.
		if (!material.stages.empty())
			material.stages.front().texture
				= material.textures[static_cast<std::size_t>(Material::TextureSlot::BaseColour)];
	}

	for (const fastgltf::Mesh& mesh : source.meshes) {
		GltfMesh converted;
		converted.name = mesh.name;
		converted.weights.reserve(mesh.weights.size());
		for (const fastgltf::num weight : mesh.weights)
			converted.weights.push_back(static_cast<float>(weight));
		const auto extras = meshExtras.find(asset.meshes.size());
		const std::vector<std::string> targetNames = extras != meshExtras.end()
			? targetNamesFromExtras(extras->second) : std::vector<std::string> {};
		for (const fastgltf::Primitive& primitive : mesh.primitives) {
			converted.primitives.push_back(convertPrimitive(primitive));
			GltfPrimitive& target = converted.primitives.back();
			for (std::size_t index = 0;
				 index < target.targets.size() && index < targetNames.size(); ++index)
				target.targets[index].name = targetNames[index];
		}
		asset.meshes.push_back(std::move(converted));
	}
	for (const fastgltf::Camera& camera : source.cameras)
		asset.cameras.push_back(convertCamera(camera));
	for (const fastgltf::Light& light : source.lights)
		asset.lights.push_back(convertLight(light));
	for (const fastgltf::Node& node : source.nodes)
		asset.nodes.push_back(convertNode(node));
	for (const fastgltf::Skin& skin : source.skins)
		asset.skins.push_back(convertSkin(skin));
	for (const fastgltf::Scene& scene : source.scenes) {
		GltfScene converted;
		converted.name = scene.name;
		for (const std::size_t root : scene.nodeIndices)
			converted.roots.push_back(static_cast<std::uint32_t>(root));
		asset.scenes.push_back(std::move(converted));
	}
	if (source.defaultScene)
		asset.defaultScene = static_cast<std::uint32_t>(*source.defaultScene);
	for (const fastgltf::Animation& animation : source.animations) {
		asset.animations.push_back({ animation.name,
									 static_cast<std::uint32_t>(animation.channels.size()),
									 static_cast<std::uint32_t>(animation.samplers.size()) });
		GltfAnimationClip clip;
		clip.name = animation.name;
		for (const fastgltf::AnimationChannel& channel : animation.channels) {
			if (!channel.nodeIndex || channel.samplerIndex >= animation.samplers.size())
				continue;
			GltfAnimationChannel converted;
			converted.node = static_cast<std::uint32_t>(*channel.nodeIndex);
			switch (channel.path) {
			case fastgltf::AnimationPath::Rotation:
				converted.path = GltfAnimationPath::Rotation;
				break;
			case fastgltf::AnimationPath::Scale:
				converted.path = GltfAnimationPath::Scale;
				break;
			case fastgltf::AnimationPath::Weights:
				converted.path = GltfAnimationPath::Weights;
				break;
			case fastgltf::AnimationPath::Translation:
			default:
				converted.path = GltfAnimationPath::Translation;
				break;
			}
			const fastgltf::AnimationSampler& sampler = animation.samplers[channel.samplerIndex];
			converted.inputAccessor = static_cast<std::uint32_t>(sampler.inputAccessor);
			converted.outputAccessor = static_cast<std::uint32_t>(sampler.outputAccessor);
			switch (sampler.interpolation) {
			case fastgltf::AnimationInterpolation::Step:
				converted.interpolation = GltfAnimationInterpolation::Step;
				break;
			case fastgltf::AnimationInterpolation::CubicSpline:
				converted.interpolation = GltfAnimationInterpolation::CubicSpline;
				break;
			case fastgltf::AnimationInterpolation::Linear:
			default:
				converted.interpolation = GltfAnimationInterpolation::Linear;
				break;
			}
			clip.channels.push_back(converted);
		}
		if (!clip.channels.empty())
			asset.animationClips.push_back(std::move(clip));
	}
	return asset;
}

} // namespace

namespace {

/// @brief Extensions the importer enables, and therefore the ones it can honour.
constexpr fastgltf::Extensions kExtensions = fastgltf::Extensions::KHR_texture_transform
	| fastgltf::Extensions::KHR_materials_emissive_strength
	| fastgltf::Extensions::KHR_materials_unlit
	| fastgltf::Extensions::KHR_materials_pbrSpecularGlossiness
	| fastgltf::Extensions::KHR_materials_specular
	| fastgltf::Extensions::KHR_materials_ior
	| fastgltf::Extensions::KHR_materials_clearcoat
	| fastgltf::Extensions::KHR_materials_sheen
	| fastgltf::Extensions::KHR_materials_transmission
	| fastgltf::Extensions::KHR_materials_volume
	| fastgltf::Extensions::KHR_materials_iridescence
	| fastgltf::Extensions::KHR_materials_anisotropy
	| fastgltf::Extensions::KHR_materials_dispersion
	| fastgltf::Extensions::KHR_lights_punctual
	| fastgltf::Extensions::EXT_mesh_gpu_instancing;

/**
 * @brief Reads the raw JSON document for extension metadata and unsupported-extension gates.
 *
 * `KHR_texture_basisu` can only be honoured when every texture it wraps still carries a core
 * `source` fallback; a required Basis extension, or a texture whose only source is Basis, is
 * refused by name because the tree has no Basis Universal transcoder. The helper also mirrors
 * `extensionsRequired` into the asset for diagnostics.
 */
bool checkUnsupportedExtensions(GltfAsset& asset, std::span<const std::byte> bytes,
								GltfImportResult& result)
{
	std::string_view json = glbJsonChunk(bytes);
	if (json.empty())
		json = { reinterpret_cast<const char*>(bytes.data()), bytes.size() };
	const nlohmann::json document = nlohmann::json::parse(json.begin(), json.end(), nullptr, false);
	if (document.is_discarded() || !document.is_object())
		return true;

	const auto readNames = [&](const char* key, std::vector<std::string>& destination) {
		const auto entry = document.find(key);
		if (entry == document.end() || !entry->is_array())
			return false;
		destination.clear();
		for (const nlohmann::json& value : *entry)
			if (value.is_string())
				destination.push_back(value.get<std::string>());
		return true;
	};
	readNames("extensionsUsed", asset.extensionsUsed);
	readNames("extensionsRequired", asset.extensionsRequired);

	const auto hasName = [](const std::vector<std::string>& names, const char* wanted) {
		return std::find(names.begin(), names.end(), wanted) != names.end();
	};
	if (hasName(asset.extensionsRequired, "KHR_texture_basisu")) {
		result.status = GltfImportStatus::UnsupportedExtension;
		result.message = "KHR_texture_basisu is required, but this build has no Basis Universal "
						 "transcoder; see docs/graphics/TEXTURE_COMPRESSION.md section 4.";
		return false;
	}
	if (!hasName(asset.extensionsUsed, "KHR_texture_basisu"))
		return true;

	const auto textures = document.find("textures");
	if (textures != document.end() && textures->is_array()) {
		for (std::size_t index = 0; index < textures->size(); ++index) {
			const nlohmann::json& texture = (*textures)[index];
			if (!texture.is_object())
				continue;
			const auto extensions = texture.find("extensions");
			if (extensions == texture.end() || !extensions->is_object())
				continue;
			const auto basisu = extensions->find("KHR_texture_basisu");
			if (basisu == extensions->end() || !basisu->is_object())
				continue;
			const auto source = texture.find("source");
			const bool hasCoreFallback = source != texture.end() && source->is_number_integer()
				&& source->get<long long>() >= 0;
			if (!hasCoreFallback) {
				result.status = GltfImportStatus::UnsupportedExtension;
				result.message = "texture " + std::to_string(index)
					+ " is only supplied through KHR_texture_basisu, which needs a Basis Universal "
					  "transcoder; see docs/graphics/TEXTURE_COMPRESSION.md section 4.";
				return false;
			}
		}
	}
	return true;
}

/**
 * @brief Reads `KHR_materials_scatter` fields, which fastgltf does not know yet.
 *
 * The draft extension lives only in the raw JSON, so this small second pass fills the scatter
 * fields on the materials `buildAsset` produced. Unknown or malformed JSON leaves the material
 * unchanged rather than failing the whole import.
 */
void applyScatterExtensions(GltfAsset& asset, std::span<const std::byte> bytes)
{
	std::string_view json = glbJsonChunk(bytes);
	if (json.empty())
		json = { reinterpret_cast<const char*>(bytes.data()), bytes.size() };
	const nlohmann::json document = nlohmann::json::parse(json.begin(), json.end(), nullptr, false);
	if (document.is_discarded() || !document.is_object())
		return;
	const auto materials = document.find("materials");
	if (materials == document.end() || !materials->is_array())
		return;
	const std::size_t count = std::min(asset.materials.size(), materials->size());
	for (std::size_t i = 0; i < count; ++i) {
		const nlohmann::json& materialJson = (*materials)[i];
		if (!materialJson.is_object())
			continue;
		const auto extensions = materialJson.find("extensions");
		if (extensions == materialJson.end() || !extensions->is_object())
			continue;
		const auto scatter = extensions->find("KHR_materials_scatter");
		if (scatter == extensions->end() || !scatter->is_object())
			continue;
		Material::MaterialDescription& material = asset.materials[i];
		material.scatterStrength = scatter->value("scatterStrengthFactor", 1.0f);
		material.scatterAnisotropy = scatter->value("scatterAnisotropy", 0.0f);
		if (const auto colour = scatter->find("multiscatterColorFactor");
			colour != scatter->end() && colour->is_array() && colour->size() >= 3) {
			material.multiscatterColourFactor = glm::vec3(
				(*colour)[0].get<float>(), (*colour)[1].get<float>(), (*colour)[2].get<float>());
		}
		if (const auto texture = scatter->find("multiscatterColorTexture");
			texture != scatter->end() && texture->is_object()) {
			const auto index = texture->find("index");
			if (index != texture->end() && index->is_number_unsigned()) {
				Material::TextureBinding& binding = material.textures[
					static_cast<std::size_t>(Material::TextureSlot::MultiscatterColour)];
				binding.texture = index->get<std::uint32_t>();
				if (const auto texCoord = texture->find("texCoord");
					texCoord != texture->end() && texCoord->is_number_unsigned()) {
					binding.texCoord = texCoord->get<std::uint32_t>();
				}
				if (const auto texExtensions = texture->find("extensions");
					texExtensions != texture->end() && texExtensions->is_object()) {
					const auto transform = texExtensions->find("KHR_texture_transform");
					if (transform != texExtensions->end() && transform->is_object()) {
						binding.transform.enabled = true;
						if (const auto offset = transform->find("offset");
							offset != transform->end() && offset->is_array() && offset->size() >= 2) {
							binding.transform.offset = glm::vec2((*offset)[0].get<float>(),
								(*offset)[1].get<float>());
						}
						if (const auto scale = transform->find("scale");
							scale != transform->end() && scale->is_array() && scale->size() >= 2) {
							binding.transform.scale = glm::vec2((*scale)[0].get<float>(),
								(*scale)[1].get<float>());
						}
						binding.transform.rotation =
							transform->value("rotation", 0.0f);
						if (const auto texCoord = transform->find("texCoord");
							texCoord != transform->end() && texCoord->is_number_unsigned()) {
							binding.texCoord = texCoord->get<std::uint32_t>();
						}
					}
				}
			}
		}
	}
}

/**
 * @brief The one import path the public functions share.
 * @param bytes Document bytes.
 * @param directory Directory external buffers and images resolve against.
 * @param options fastgltf options (whether to load sidecar files).
 * @param nameHint Asset name to prefer.
 * @return The result.
 */
GltfImportResult importBytes(std::span<const std::byte> bytes,
							 const std::filesystem::path& directory,
							 fastgltf::Options options, std::string_view nameHint)
{
	GltfImportResult result;
	if (bytes.empty()) {
		result.status = GltfImportStatus::EmptyInput;
		result.message = "the document is empty";
		return result;
	}
	result.version = detectGltfVersion(bytes);
	if (result.version.major != 0 && !result.version.isSupported()) {
		result.status = GltfImportStatus::UnsupportedVersion;
		result.message = "glTF " + std::to_string(result.version.major) + "."
			+ std::to_string(result.version.minor)
			+ " is not supported: this importer reads 2.0. The 1.0 up-conversion table is in "
			  "docs/graphics/MATERIALS.md section 6.";
		return result;
	}
	if (!checkUnsupportedExtensions(result.asset, bytes, result))
		return result;

	auto data = fastgltf::GltfDataBuffer::FromBytes(bytes.data(), bytes.size());
	if (!data) {
		result.status = GltfImportStatus::InvalidContainer;
		result.message = fastgltf::getErrorMessage(data.error());
		return result;
	}
	// `mesh.extras.targetNames` is the only morph-target name glTF has; fastgltf leaves
	// `extras` to the callback, whose user pointer is the map the import fills.
	std::map<std::size_t, std::string> meshExtras;
	fastgltf::Parser parser(kExtensions);
	parser.setUserPointer(&meshExtras);
	auto bindExtrasCallback = [](auto& p) {
		if constexpr (std::is_same_v<fastgltf::ExtrasParseCallback,
									 void(std::string_view, std::size_t, fastgltf::Category, void*)>) {
			p.setExtrasParseCallback(&collectMeshExtrasText);
		} else {
			p.setExtrasParseCallback(&collectMeshExtrasDom);
		}
	};
	bindExtrasCallback(parser);
	auto document = parser.loadGltf(*data, directory, options, fastgltf::Category::All);
	if (!document) {
		result.status = GltfImportStatus::ParseError;
		result.message = fastgltf::getErrorMessage(document.error());
		return result;
	}
	const std::vector<std::string> rawExtensionsUsed = result.asset.extensionsUsed;
	const std::vector<std::string> rawExtensionsRequired = result.asset.extensionsRequired;
	result.asset = buildAsset(*document, nameHint, meshExtras);
	if (!rawExtensionsUsed.empty())
		result.asset.extensionsUsed = rawExtensionsUsed;
	if (!rawExtensionsRequired.empty())
		result.asset.extensionsRequired = rawExtensionsRequired;
	applyScatterExtensions(result.asset, bytes);
	if (result.version.major == 0)
		result.version = GltfVersion { 2, 0 };
	return result;
}

} // namespace

GltfVersion detectGltfVersion(std::span<const std::byte> bytes)
{
	const std::string_view json = glbJsonChunk(bytes);
	if (!json.empty())
		return detectGltfVersion(json);
	if (bytes.empty())
		return {};
	return detectGltfVersion(
		std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
}

GltfVersion detectGltfVersion(std::string_view json)
{
	return parseVersionString(findAssetVersionText(json));
}

GltfImportResult importGltf(std::span<const std::byte> bytes, std::string_view nameHint)
{
	return importBytes(bytes, std::filesystem::path(), fastgltf::Options::None, nameHint);
}

GltfImportResult importGltfFile(const std::filesystem::path& path, std::string_view nameHint)
{
	GltfImportResult result;
	Euph::Io::File file(path.string().c_str(), Elv::Io::Mode::READ);
	if (!file.isValid()) {
		result.status = GltfImportStatus::EmptyInput;
		result.message = "the file could not be opened: " + path.string();
		return result;
	}
	std::vector<std::byte> bytes(file.size());
	std::size_t readBytes = 0;
	while (readBytes < bytes.size()) {
		const std::size_t chunk = file.read(bytes.data() + readBytes, 1, bytes.size() - readBytes);
		if (chunk == 0)
			break;
		readBytes += chunk;
	}
	bytes.resize(readBytes);

	const std::string fallback = path.stem().string();
	const std::string_view name = nameHint.empty() ? std::string_view(fallback) : nameHint;
	return importBytes(bytes, path.parent_path(), fastgltf::Options::LoadExternalBuffers, name);
}

GltfImportResult importGltfText(std::string_view json, std::string_view nameHint)
{
	const auto* begin = reinterpret_cast<const std::byte*>(json.data());
	return importBytes(std::span<const std::byte>(begin, json.size()),
					   std::filesystem::path(), fastgltf::Options::None, nameHint);
}


} // namespace Asset
} // namespace Lotte







