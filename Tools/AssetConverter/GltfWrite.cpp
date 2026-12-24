/**
 * @file GltfWrite.cpp
 * @brief The canonical-to-glTF direction: `.lmesh` + `.lss` to a glTF 2.0 document.
 *
 * The writer owns no schema of its own: every field it emits is a field
 * `Lotte::Asset::importGltfFile` reads back (`Lib/Lotte/Asset/LteGltfIO.cpp`), so a document
 * this file writes is one the runtime's importer accepts. Materials carry the Khronos
 * extensions the model supports (`KHR_materials_emissive_strength`, `..._unlit`, `..._ior`,
 * `..._specular`, `..._clearcoat`, `..._sheen`, `..._transmission`, `..._volume`,
 * `..._iridescence`, `..._anisotropy`, `..._dispersion`) plus the tree's own
 * `KHR_materials_scatter`; a sampler's anisotropy and LOD bias and a UV transform have no
 * glTF spelling and are reported, not invented.
 */
#include "AssetConvert.hpp"
#include <Lotte/GFX/LteVertexFormat.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

namespace AssetConvert {

namespace {

namespace fs = std::filesystem;
using json = nlohmann::json;

/// @brief One material plus the script-local texture path table its bindings index.
struct LoadedMaterial {
	Lotte::Material::MaterialDescription description;
	/// @brief Paths, index for index with `description.textures[].texture`.
	std::vector<std::string> texturePaths;
};

/// @brief Reads a `.lss` into materials, reporting diagnostics as the error.
/// @param path File to read; empty means "no material table".
/// @param out Receives one entry per surface, in file order.
/// @param report Receives the diagnostics when parsing fails.
/// @return True when the file was absent or parsed cleanly.
bool loadMaterials(const fs::path& path, std::vector<LoadedMaterial>& out,
				   ConversionReport& report)
{
	if (path.empty())
		return true;
	std::ifstream input(path);
	if (!input) {
		report.error = "cannot read '" + path.string() + "'";
		return false;
	}
	std::vector<Lotte::Material::SurfaceScript> scripts;
	std::vector<Lotte::Material::ScriptDiagnostic> diagnostics;
	if (!Lotte::Material::parseSurfaceScripts(input, scripts, &diagnostics)) {
		for (const Lotte::Material::ScriptDiagnostic& diagnostic : diagnostics)
			report.lines.push_back("'" + path.string() + "':" + std::to_string(diagnostic.line)
								   + ": " + diagnostic.message);
		report.error = "'" + path.string() + "' has " + std::to_string(diagnostics.size())
					   + " diagnostic(s)";
		return false;
	}
	out.reserve(scripts.size());
	for (std::size_t index = 0; index < scripts.size(); ++index) {
		LoadedMaterial material;
		material.description
			= Lotte::Material::toMaterial(scripts[index], static_cast<std::uint32_t>(index));
		material.texturePaths = scripts[index].texturePaths;
		out.push_back(std::move(material));
	}
	return true;
}

/// @brief glTF wrap enum for a Kaldi wrapping mode.
int gltfWrap(Kld::SamplerWrapping wrapping)
{
	switch (wrapping) {
	case Kld::SamplerWrapping::CLAMP_TO_EDGE:
	case Kld::SamplerWrapping::CLAMP_TO_BORDER:
		return 33071;
	case Kld::SamplerWrapping::MIRRORED_REPEAT:
		return 33648;
	case Kld::SamplerWrapping::REPEAT:
	default:
		return 10497;
	}
}

/// @brief glTF filter enums (min, mag) for a Kaldi filtering mode.
std::pair<int, int> gltfFilters(Kld::SamplerFiltering filtering)
{
	switch (filtering) {
	case Kld::SamplerFiltering::NEAREST:
		return { 9728, 9728 };
	case Kld::SamplerFiltering::LINEAR:
		return { 9729, 9729 };
	case Kld::SamplerFiltering::NEAREST_MIPMAP_NEAREST:
		return { 9984, 9728 };
	case Kld::SamplerFiltering::LINEAR_MIPMAP_NEAREST:
		return { 9985, 9729 };
	case Kld::SamplerFiltering::NEAREST_MIPMAP_LINEAR:
		return { 9986, 9728 };
	case Kld::SamplerFiltering::LINEAR_MIPMAP_LINEAR:
	default:
		return { 9987, 9729 };
	}
}

/// @brief The growing glTF document: JSON arrays plus the one binary buffer they point into.
struct GltfDocument {
	json bufferViews = json::array();
	json accessors = json::array();
	json images = json::array();
	json samplers = json::array();
	json textures = json::array();
	json materials = json::array();
	json meshes = json::array();
	std::set<std::string> extensionsUsed;
	/// @brief Texture cache: image path and sampler key to texture index.
	std::map<std::string, int> textureCache;
	/// @brief The single binary buffer.
	std::vector<std::byte> binary;
	/// @brief Sampler properties glTF cannot carry, reported once each.
	std::set<std::string> samplerNotes;
};

/// @brief Pads the buffer to a four-byte boundary, as glTF requires of accessor views.
void alignBuffer(GltfDocument& document)
{
	while (document.binary.size() % 4 != 0)
		document.binary.push_back(std::byte { 0 });
}

/// @brief Appends a buffer view.
/// @param document Document to extend.
/// @param bytes View contents.
/// @param target glTF buffer target (34962 array buffer, 34963 element buffer), or 0.
/// @return The view index.
int addBufferView(GltfDocument& document, std::span<const std::byte> bytes, int target)
{
	alignBuffer(document);
	json view = { { "buffer", 0 },
				  { "byteOffset", document.binary.size() },
				  { "byteLength", bytes.size() } };
	if (target != 0)
		view["target"] = target;
	document.bufferViews.push_back(view);
	document.binary.insert(document.binary.end(), bytes.begin(), bytes.end());
	return static_cast<int>(document.bufferViews.size()) - 1;
}

/// @brief Type name of a float attribute with @p components components.
const char* attributeType(std::size_t components)
{
	switch (components) {
	case 2:
		return "VEC2";
	case 3:
		return "VEC3";
	case 4:
		return "VEC4";
	case 9:
		return "MAT3";
	case 16:
		return "MAT4";
	default:
		return "SCALAR";
	}
}

/// @brief Appends a float accessor over a vertex array.
/// @param document Document to extend.
/// @param values Floats, `components` per element.
/// @param components Components per element.
/// @param bounds Whether to write `min` / `max` (glTF requires it for `POSITION`).
/// @param target glTF buffer-view target (34962 array buffer), or 0 for an animation or skin
///        accessor.
/// @return The accessor index.
int addFloatAccessor(GltfDocument& document, const std::vector<float>& values,
					 std::size_t components, bool bounds, int target = 34962)
{
	const auto bytes = std::span<const std::byte>(reinterpret_cast<const std::byte*>(values.data()),
												  values.size() * sizeof(float));
	const int view = addBufferView(document, bytes, target);
	const std::size_t count = components == 0 ? 0 : values.size() / components;
	json accessor = { { "bufferView", view },
					  { "componentType", 5126 },
					  { "count", count },
					  { "type", attributeType(components) } };
	if (bounds && count > 0) {
		json minimum = json::array();
		json maximum = json::array();
		for (std::size_t component = 0; component < components; ++component) {
			float low = values[component];
			float high = values[component];
			for (std::size_t element = 1; element < count; ++element) {
				const float value = values[element * components + component];
				low = std::min(low, value);
				high = std::max(high, value);
			}
			minimum.push_back(low);
			maximum.push_back(high);
		}
		accessor["min"] = minimum;
		accessor["max"] = maximum;
	}
	document.accessors.push_back(accessor);
	return static_cast<int>(document.accessors.size()) - 1;
}

/// @brief Appends an unsigned-32-bit index accessor.
/// @param document Document to extend.
/// @param indices Indices of one primitive.
/// @return The accessor index.
int addIndexAccessor(GltfDocument& document, const std::vector<std::uint32_t>& indices)
{
	const auto bytes = std::span<const std::byte>(reinterpret_cast<const std::byte*>(indices.data()),
												  indices.size() * sizeof(std::uint32_t));
	const int view = addBufferView(document, bytes, 34963);
	document.accessors.push_back({ { "bufferView", view },
								   { "componentType", 5125 },
								   { "count", indices.size() },
								   { "type", "SCALAR" } });
	return static_cast<int>(document.accessors.size()) - 1;
}

/// @brief Creates or reuses a glTF texture for one path and sampler.
/// @param document Document to extend.
/// @param path Image URI; empty means the binding had no resolvable path.
/// @param sampler Sampler the material asked for.
/// @param report Receives a note for every sampler property glTF cannot express.
/// @return The glTF texture index, or -1.
int textureFor(GltfDocument& document, const std::string& path,
			   const Lotte::Material::SamplerDescription& sampler, ConversionReport& report)
{
	if (path.empty())
		return -1;
	const auto [minFilter, magFilter] = gltfFilters(sampler.filtering);
	const std::string key = path + "|" + std::to_string(gltfWrap(sampler.wrapS)) + "|"
							+ std::to_string(gltfWrap(sampler.wrapT)) + "|"
							+ std::to_string(minFilter);
	if (const auto found = document.textureCache.find(key); found != document.textureCache.end())
		return found->second;
	if (sampler.maxAnisotropy != 1.0f && document.samplerNotes.insert("maxAnisotropy").second)
		report.lines.push_back("sampler maxAnisotropy has no glTF spelling: dropped");
	if (sampler.lodBias != 0.0f && document.samplerNotes.insert("lodBias").second)
		report.lines.push_back("sampler lodBias has no glTF spelling: dropped");
	if (sampler.wrapR != Kld::SamplerWrapping::REPEAT
		&& document.samplerNotes.insert("wrapR").second)
		report.lines.push_back("sampler wrapR has no glTF spelling: dropped");
	document.samplers.push_back(json { { "magFilter", magFilter },
									   { "minFilter", minFilter },
									   { "wrapS", gltfWrap(sampler.wrapS) },
									   { "wrapT", gltfWrap(sampler.wrapT) } });
	document.images.push_back(json { { "uri", path } });
	document.textures.push_back(json { { "sampler", document.samplers.size() - 1 },
									   { "source", document.images.size() - 1 } });
	const int index = static_cast<int>(document.textures.size()) - 1;
	document.textureCache.emplace(key, index);
	return index;
}

/// @brief glTF `textureInfo` for one bound slot; a null JSON when the slot is unbound.
/// @param document Document to extend.
/// @param material Material whose slot is read.
/// @param slot Slot to read.
/// @param report Receives the sampler notes.
/// @return `{ "index": n, "texCoord": t }`, or a null JSON.
json textureInfo(GltfDocument& document, const LoadedMaterial& material,
				 Lotte::Material::TextureSlot slot, ConversionReport& report)
{
	using namespace Lotte::Material;
	const TextureBinding& binding = material.description.textures[static_cast<std::size_t>(slot)];
	if (!binding.isBound())
		return json();
	const std::string path = binding.texture < material.texturePaths.size()
								 ? material.texturePaths[binding.texture]
								 : std::string {};
	const SamplerDescription& sampler
		= binding.sampler ? *binding.sampler
						  : (material.description.samplerOverride ? *material.description.samplerOverride
																  : defaultSampler);
	const int index = textureFor(document, path, sampler, report);
	if (index < 0)
		return json();
	json info = { { "index", index } };
	if (binding.texCoord != 0)
		info["texCoord"] = binding.texCoord;
	return info;
}

/// @brief Records one extension as used and stores its object under @p extensions.
void useExtension(GltfDocument& document, json& extensions, const char* name, json body)
{
	extensions[name] = std::move(body);
	document.extensionsUsed.insert(name);
}

/// @brief Three-component JSON array for a linear RGB colour.
json rgb(const glm::vec3& colour)
{
	return json::array({ colour.r, colour.g, colour.b });
}

/// @brief Writes one material as a glTF `material` object.
/// @param document Document to extend (textures, extensions-used).
/// @param material Material to write.
/// @param report Receives the sampler notes.
/// @return The `material` object.
json materialJson(GltfDocument& document, const LoadedMaterial& material, ConversionReport& report)
{
	using namespace Lotte::Material;
	const MaterialDescription& m = material.description;
	const auto bound = [&](TextureSlot slot) {
		return m.textures[static_cast<std::size_t>(slot)].isBound();
	};
	json out = json::object();
	if (!m.name.empty())
		out["name"] = m.name;

	json pbr = json::object();
	pbr["baseColorFactor"] = json::array(
		{ m.baseColourFactor.r, m.baseColourFactor.g, m.baseColourFactor.b, m.baseColourFactor.a });
	pbr["metallicFactor"] = m.metallicFactor;
	pbr["roughnessFactor"] = m.roughnessFactor;
	if (json info = textureInfo(document, material, TextureSlot::BaseColour, report); !info.is_null())
		pbr["baseColorTexture"] = info;
	if (json info = textureInfo(document, material, TextureSlot::MetallicRoughness, report);
		!info.is_null())
		pbr["metallicRoughnessTexture"] = info;
	out["pbrMetallicRoughness"] = pbr;

	if (json info = textureInfo(document, material, TextureSlot::Normal, report); !info.is_null()) {
		info["scale"] = m.normalScale;
		out["normalTexture"] = info;
	}
	if (json info = textureInfo(document, material, TextureSlot::Occlusion, report); !info.is_null()) {
		info["strength"] = m.occlusionStrength;
		out["occlusionTexture"] = info;
	}
	if (json info = textureInfo(document, material, TextureSlot::Emissive, report); !info.is_null())
		out["emissiveTexture"] = info;
	out["emissiveFactor"] = rgb(m.emissiveFactor);
	switch (m.alphaMode) {
	case AlphaMode::Blend:
		out["alphaMode"] = "BLEND";
		break;
	case AlphaMode::Mask:
		out["alphaMode"] = "MASK";
		out["alphaCutoff"] = m.alphaCutoff;
		break;
	case AlphaMode::Opaque:
	default:
		out["alphaMode"] = "OPAQUE";
		break;
	}
	if (m.doubleSided)
		out["doubleSided"] = true;

	json extensions = json::object();
	if (m.emissiveStrength != 1.0f)
		useExtension(document, extensions, "KHR_materials_emissive_strength",
					 { { "emissiveStrength", m.emissiveStrength } });
	if (m.unlit)
		useExtension(document, extensions, "KHR_materials_unlit", json::object());
	if (m.ior != 1.5f)
		useExtension(document, extensions, "KHR_materials_ior", { { "ior", m.ior } });

	json specular = json::object();
	if (m.specularFactor != 1.0f)
		specular["specularFactor"] = m.specularFactor;
	if (m.specularColourFactor != glm::vec3(1.0f))
		specular["specularColorFactor"] = rgb(m.specularColourFactor);
	if (json info = textureInfo(document, material, TextureSlot::Specular, report); !info.is_null())
		specular["specularTexture"] = info;
	if (json info = textureInfo(document, material, TextureSlot::SpecularColour, report);
		!info.is_null())
		specular["specularColorTexture"] = info;
	if (!specular.empty())
		useExtension(document, extensions, "KHR_materials_specular", specular);

	json clearcoat = json::object();
	if (m.clearcoatFactor != 0.0f)
		clearcoat["clearcoatFactor"] = m.clearcoatFactor;
	if (m.clearcoatRoughness != 0.0f)
		clearcoat["clearcoatRoughnessFactor"] = m.clearcoatRoughness;
	if (json info = textureInfo(document, material, TextureSlot::Clearcoat, report); !info.is_null())
		clearcoat["clearcoatTexture"] = info;
	if (json info = textureInfo(document, material, TextureSlot::ClearcoatRoughness, report);
		!info.is_null())
		clearcoat["clearcoatRoughnessTexture"] = info;
	if (json info = textureInfo(document, material, TextureSlot::ClearcoatNormal, report);
		!info.is_null()) {
		info["scale"] = m.clearcoatNormalScale;
		clearcoat["clearcoatNormalTexture"] = info;
	}
	if (!clearcoat.empty())
		useExtension(document, extensions, "KHR_materials_clearcoat", clearcoat);

	json sheen = json::object();
	if (m.sheenColourFactor != glm::vec3(0.0f))
		sheen["sheenColorFactor"] = rgb(m.sheenColourFactor);
	if (m.sheenRoughness != 0.0f)
		sheen["sheenRoughnessFactor"] = m.sheenRoughness;
	if (json info = textureInfo(document, material, TextureSlot::SheenColour, report); !info.is_null())
		sheen["sheenColorTexture"] = info;
	if (json info = textureInfo(document, material, TextureSlot::SheenRoughness, report);
		!info.is_null())
		sheen["sheenRoughnessTexture"] = info;
	if (!sheen.empty())
		useExtension(document, extensions, "KHR_materials_sheen", sheen);

	if (m.transmissionFactor != 0.0f || bound(TextureSlot::Transmission)) {
		json transmission = { { "transmissionFactor", m.transmissionFactor } };
		if (json info = textureInfo(document, material, TextureSlot::Transmission, report);
			!info.is_null())
			transmission["transmissionTexture"] = info;
		useExtension(document, extensions, "KHR_materials_transmission", transmission);
	}
	if (m.thicknessFactor != 0.0f || bound(TextureSlot::Thickness)) {
		json volume = { { "thicknessFactor", m.thicknessFactor } };
		if (std::isfinite(m.attenuationDistance))
			volume["attenuationDistance"] = m.attenuationDistance;
		volume["attenuationColor"] = rgb(m.attenuationColour);
		if (json info = textureInfo(document, material, TextureSlot::Thickness, report);
			!info.is_null())
			volume["thicknessTexture"] = info;
		useExtension(document, extensions, "KHR_materials_volume", volume);
	}
	if (m.iridescenceFactor != 0.0f) {
		json iridescence = { { "iridescenceFactor", m.iridescenceFactor },
							 { "iridescenceIor", m.iridescenceIor },
							 { "iridescenceThicknessMinimum", m.iridescenceThicknessMinimum },
							 { "iridescenceThicknessMaximum", m.iridescenceThicknessMaximum } };
		if (json info = textureInfo(document, material, TextureSlot::Iridescence, report);
			!info.is_null())
			iridescence["iridescenceTexture"] = info;
		if (json info = textureInfo(document, material, TextureSlot::IridescenceThickness, report);
			!info.is_null())
			iridescence["iridescenceThicknessTexture"] = info;
		useExtension(document, extensions, "KHR_materials_iridescence", iridescence);
	}
	if (m.anisotropyStrength != 0.0f) {
		json anisotropy = { { "anisotropyStrength", m.anisotropyStrength },
							{ "anisotropyRotation", m.anisotropyRotation } };
		if (json info = textureInfo(document, material, TextureSlot::Anisotropy, report);
			!info.is_null())
			anisotropy["anisotropyTexture"] = info;
		useExtension(document, extensions, "KHR_materials_anisotropy", anisotropy);
	}
	if (m.dispersion != 0.0f)
		useExtension(document, extensions, "KHR_materials_dispersion",
					 { { "dispersion", m.dispersion } });
	if (m.scatterStrength != 0.0f || m.multiscatterColourFactor != glm::vec3(1.0f)) {
		json scatter = { { "scatterStrengthFactor", m.scatterStrength },
						 { "scatterAnisotropy", m.scatterAnisotropy },
						 { "multiscatterColorFactor", rgb(m.multiscatterColourFactor) } };
		if (json info = textureInfo(document, material, TextureSlot::MultiscatterColour, report);
			!info.is_null())
			scatter["multiscatterColorTexture"] = info;
		useExtension(document, extensions, "KHR_materials_scatter", scatter);
	}
	if (!extensions.empty())
		out["extensions"] = extensions;
	return out;
}

/// @brief One vertex channel the writer maps to a glTF attribute.
struct AttributeSpec {
	Lotte::Gfx::VertexChannel channel;
	const char* semantic;
	std::size_t components;
};

/// @brief The channels `.lmesh` and glTF both name, in a stable order.
const std::array<AttributeSpec, 15>& attributeSpecs()
{
	using Lotte::Gfx::VertexChannel;
	static const std::array<AttributeSpec, 15> specs { {
		{ VertexChannel::Position, "POSITION", 3 },
		{ VertexChannel::Normal, "NORMAL", 3 },
		{ VertexChannel::Tangent, "TANGENT", 4 },
		{ VertexChannel::Colour0, "COLOR_0", 4 },
		{ VertexChannel::Colour1, "COLOR_1", 4 },
		{ VertexChannel::Colour2, "COLOR_2", 4 },
		{ VertexChannel::Colour3, "COLOR_3", 4 },
		{ VertexChannel::TexCoord0, "TEXCOORD_0", 2 },
		{ VertexChannel::TexCoord1, "TEXCOORD_1", 2 },
		{ VertexChannel::TexCoord2, "TEXCOORD_2", 2 },
		{ VertexChannel::TexCoord3, "TEXCOORD_3", 2 },
		{ VertexChannel::TexCoord4, "TEXCOORD_4", 2 },
		{ VertexChannel::TexCoord5, "TEXCOORD_5", 2 },
		{ VertexChannel::TexCoord6, "TEXCOORD_6", 2 },
		{ VertexChannel::TexCoord7, "TEXCOORD_7", 2 },
	} };
	return specs;
}

/// @brief Reads one channel of every vertex as floats.
/// @param mesh Mesh to read.
/// @param channel Channel to read.
/// @param components Components per vertex to read.
/// @param present Set to true when the mesh has the channel.
/// @return `vertexCount * components` floats.
std::vector<float> channelValues(const Lotte::Gfx::MeshData& mesh,
								 Lotte::Gfx::VertexChannel channel, std::size_t components,
								 bool& present)
{
	std::vector<float> values(mesh.vertexCount() * components, 0.0f);
	float scratch[4] {};
	present = false;
	for (std::uint32_t vertex = 0; vertex < mesh.vertexCount(); ++vertex) {
		const std::size_t count = mesh.vertexChannel(vertex, channel, std::span<float>(scratch, 4));
		if (count == 0)
			continue;
		present = true;
		for (std::size_t component = 0; component < components && component < count; ++component)
			values[vertex * components + component] = scratch[component];
	}
	return values;
}

/// @brief Appends a normalized or raw unsigned-byte vector accessor (`JOINTS_0`, `WEIGHTS_0`).
/// @param document Document to extend.
/// @param values Floats, four per element; each is rounded and clamped into a byte.
/// @param normalized Whether the accessor declares `normalized: true`.
/// @return The accessor index.
int addByteAccessor(GltfDocument& document, const std::vector<float>& values, bool normalized)
{
	std::vector<std::uint8_t> bytes(values.size(), 0u);
	for (std::size_t index = 0; index < values.size(); ++index) {
		const float scaled = normalized ? values[index] * 255.0f : values[index];
		const float clamped = std::clamp(scaled, 0.0f, 255.0f);
		bytes[index] = static_cast<std::uint8_t>(std::lround(clamped));
	}
	const auto span = std::span<const std::byte>(reinterpret_cast<const std::byte*>(bytes.data()),
												 bytes.size());
	const int view = addBufferView(document, span, 34962);
	json accessor = { { "bufferView", view },
					  { "componentType", 5121 },
					  { "count", bytes.size() / 4 },
					  { "type", "VEC4" } };
	if (normalized)
		accessor["normalized"] = true;
	document.accessors.push_back(accessor);
	return static_cast<int>(document.accessors.size()) - 1;
}

/// @brief Writes one mesh: its attribute accessors and one primitive per submesh.
/// @param document Document to extend.
/// @param mesh Mesh to write.
/// @param materialCount Size of the material table, for the range check.
/// @param report Receives notes about dropped channels and out-of-range materials.
/// @param morph Morph record bound to this mesh, or null.
/// @param skinned Whether the mesh's joints/weights are written as glTF attributes.
/// @return The glTF `mesh` object.
json meshJson(GltfDocument& document, const Lotte::Gfx::MeshData& mesh, std::size_t materialCount,
			  ConversionReport& report, const Lotte::Asset::MorphRecord* morph, bool skinned)
{
	using Lotte::Gfx::VertexChannel;
	const std::string label = "'" + mesh.name() + "'";
	json out = json::object();
	if (!mesh.name().empty())
		out["name"] = mesh.name();
	json attributes = json::object();
	bool hasPosition = false;
	for (const AttributeSpec& spec : attributeSpecs()) {
		bool present = false;
		const std::vector<float> values = channelValues(mesh, spec.channel, spec.components, present);
		if (!present)
			continue;
		if (spec.channel == VertexChannel::Position)
			hasPosition = true;
		attributes[spec.semantic] = addFloatAccessor(document, values, spec.components,
													 spec.channel == VertexChannel::Position);
	}
	if (!hasPosition)
		report.lines.push_back(label + " has no POSITION channel: written without vertices");
	bool skinning = false;
	for (VertexChannel channel : { VertexChannel::Joints0, VertexChannel::Weights0,
								   VertexChannel::Joints1, VertexChannel::Weights1 }) {
		bool present = false;
		channelValues(mesh, channel, 1, present);
		skinning = skinning || present;
	}
	if (skinned) {
		// A skinned export writes the two channels the `.lskin` indexes: `JOINTS_0` as raw
		// unsigned bytes (the joint index into the skin's list) and `WEIGHTS_0` normalised.
		bool present = false;
		const std::vector<float> joints
			= channelValues(mesh, VertexChannel::Joints0, 4, present);
		if (present)
			attributes["JOINTS_0"] = addByteAccessor(document, joints, false);
		const std::vector<float> weights
			= channelValues(mesh, VertexChannel::Weights0, 4, present);
		if (present)
			attributes["WEIGHTS_0"] = addByteAccessor(document, weights, true);
		if (!present)
			report.lines.push_back(label + ": no WEIGHTS_0 channel; the mesh is bound to the skin "
										   "without vertex weights");
	} else if (skinning) {
		report.lines.push_back(label + ": skinning channels were not written (no .lskin "
									   "was given)");
	}

	json primitives = json::array();
	const auto addPrimitive = [&](const std::vector<std::uint32_t>& indices,
								  std::uint32_t material) {
		if (indices.empty())
			return;
		json primitive = json::object();
		primitive["attributes"] = attributes;
		primitive["indices"] = addIndexAccessor(document, indices);
		primitive["mode"] = 4;
		if (material < materialCount) {
			primitive["material"] = material;
		} else if (material != ~std::uint32_t(0)) {
			report.lines.push_back(label + ": submesh material " + std::to_string(material)
								   + " is outside the material table: left unassigned");
		}
		primitives.push_back(primitive);
	};
	if (mesh.submeshes().empty()) {
		std::vector<std::uint32_t> indices;
		for (std::uint32_t index = 0; index < mesh.indexCount(); ++index)
			indices.push_back(mesh.indices()[index]);
		for (std::uint32_t vertex = 0; indices.empty() && vertex < mesh.vertexCount(); ++vertex)
			indices.push_back(vertex);
		addPrimitive(indices, ~std::uint32_t(0));
	} else {
		for (const Lotte::Gfx::MeshSubmesh& submesh : mesh.submeshes()) {
			std::vector<std::uint32_t> indices;
			for (std::uint32_t index = 0; index < submesh.indexCount; ++index) {
				const std::uint64_t source = static_cast<std::uint64_t>(submesh.indexOffset) + index;
				if (source >= mesh.indices().size())
					break;
				const std::int64_t value
					= static_cast<std::int64_t>(mesh.indices()[source]) + submesh.vertexOffset;
				indices.push_back(static_cast<std::uint32_t>(value < 0 ? 0 : value));
			}
			addPrimitive(indices, submesh.material);
		}
	}
	out["primitives"] = primitives;
	if (morph != nullptr && morph->set.targetCount() != 0) {
		// glTF's morph targets: `mesh.weights` for the defaults, one `targets` object per
		// primitive, and the names in `extras.targetNames` - the one place glTF can keep them.
		const Lotte::Gfx::MorphTargetSet& set = morph->set;
		json weights = json::array();
		for (const float weight : set.weights())
			weights.push_back(weight);
		json targets = json::array();
		json names = json::array();
		for (const Lotte::Gfx::MorphTarget& target : set.targets()) {
			json entry = json::object();
			const auto addDeltas = [&](const char* semantic, const std::vector<glm::fvec3>& deltas) {
				if (deltas.empty())
					return;
				std::vector<float> values;
				values.reserve(deltas.size() * 3);
				for (const glm::fvec3& delta : deltas) {
					values.push_back(delta.x);
					values.push_back(delta.y);
					values.push_back(delta.z);
				}
				entry[semantic] = addFloatAccessor(document, values, 3, false);
			};
			addDeltas("POSITION", target.positions);
			addDeltas("NORMAL", target.normals);
			addDeltas("TANGENT", target.tangents);
			targets.push_back(entry);
			names.push_back(target.name);
		}
		if (!targets.empty()) {
			out["weights"] = weights;
			out["extras"] = { { "targetNames", names } };
			for (json& primitive : out["primitives"])
				primitive["targets"] = targets;
		}
	}
	return out;
}

} // namespace

bool toGltf(const CanonicalAssets& assets, const fs::path& output, ConversionReport& report)
{
	std::vector<LoadedMaterial> materialList;
	if (!loadMaterials(assets.materials, materialList, report))
		return false;

	// The records first: a read failure must not leave half a document on disk.
	Lotte::Asset::SkeletonRecord skeleton;
	if (!assets.skeleton.empty()) {
		std::string error;
		std::optional<Lotte::Asset::SkeletonRecord> loaded = loadSkeleton(assets.skeleton, error);
		if (!loaded.has_value()) {
			report.error = error;
			return false;
		}
		skeleton = std::move(*loaded);
	}
	std::vector<Lotte::Asset::SkinRecord> skins;
	for (const fs::path& path : assets.skins) {
		std::string error;
		std::optional<Lotte::Asset::SkinRecord> loaded = loadSkin(path, error);
		if (!loaded.has_value()) {
			report.error = error;
			return false;
		}
		skins.push_back(std::move(*loaded));
	}
	std::vector<std::optional<Lotte::Asset::MorphRecord>> morphs(assets.meshes.size());
	for (std::size_t index = 0; index < assets.morphs.size() && index < morphs.size(); ++index) {
		if (assets.morphs[index].empty())
			continue;
		std::string error;
		std::optional<Lotte::Asset::MorphRecord> loaded = loadMorph(assets.morphs[index], error);
		if (!loaded.has_value()) {
			report.error = error;
			return false;
		}
		morphs[index] = std::move(*loaded);
	}
	std::vector<Lotte::Asset::ClipRecord> clips;
	for (const fs::path& path : assets.clips) {
		std::string error;
		std::optional<Lotte::Asset::ClipRecord> loaded = loadClip(path, error);
		if (!loaded.has_value()) {
			report.error = error;
			return false;
		}
		clips.push_back(std::move(*loaded));
	}

	GltfDocument document;
	for (const LoadedMaterial& material : materialList)
		document.materials.push_back(materialJson(document, material, report));

	// The node list: skeleton joints first, so a skin's `joints` are indices into it.
	json nodes = json::array();
	std::vector<int> jointNode(skeleton.joints.size(), -1);
	std::map<std::string, int> jointByName;
	for (std::size_t index = 0; index < skeleton.joints.size(); ++index) {
		const Lotte::Asset::SkeletonJoint& joint = skeleton.joints[index];
		json node = { { "name", joint.name } };
		if (joint.restTranslation != glm::vec3(0.0f)) {
			node["translation"] = { joint.restTranslation.x, joint.restTranslation.y,
									joint.restTranslation.z };
		}
		if (joint.restRotation.w != 1.0f || joint.restRotation.x != 0.0f
			|| joint.restRotation.y != 0.0f || joint.restRotation.z != 0.0f) {
			node["rotation"] = { joint.restRotation.x, joint.restRotation.y,
								 joint.restRotation.z, joint.restRotation.w };
		}
		if (joint.restScale != glm::vec3(1.0f))
			node["scale"] = { joint.restScale.x, joint.restScale.y, joint.restScale.z };
		nodes.push_back(node);
		jointNode[index] = static_cast<int>(index);
		jointByName.emplace(joint.name, static_cast<int>(index));
	}
	std::vector<int> skeletonRoots;
	for (std::size_t index = 0; index < skeleton.joints.size(); ++index) {
		std::vector<int> children;
		for (std::size_t child = 0; child < skeleton.joints.size(); ++child) {
			if (skeleton.joints[child].parent == static_cast<std::int32_t>(index))
				children.push_back(jointNode[child]);
		}
		if (!children.empty())
			nodes[index]["children"] = children;
		if (skeleton.joints[index].parent < 0)
			skeletonRoots.push_back(jointNode[index]);
	}

	json skinsJson = json::array();
	for (const Lotte::Asset::SkinRecord& skin : skins) {
		json joints = json::array();
		bool resolved = true;
		for (const std::string& joint : skin.joints) {
			const auto found = jointByName.find(joint);
			if (found == jointByName.end()) {
				resolved = false;
				break;
			}
			joints.push_back(found->second);
		}
		if (!resolved) {
			report.lines.push_back("skin '" + skin.name + "': a joint name does not resolve in "
				"skeleton '" + skin.skeleton + "'; the skin was skipped");
			continue;
		}
		json entry = { { "name", skin.name }, { "joints", joints } };
		if (!skin.inverseBindMatrices.empty()) {
			std::vector<float> values;
			values.reserve(skin.inverseBindMatrices.size() * 16);
			for (const glm::mat4& matrix : skin.inverseBindMatrices) {
				for (glm::length_t column = 0; column < 4; ++column) {
					for (glm::length_t row = 0; row < 4; ++row)
						values.push_back(matrix[column][row]);
				}
			}
			entry["inverseBindMatrices"] = addFloatAccessor(document, values, 16, false, 0);
		}
		if (skeleton.rootJoint >= 0
			&& static_cast<std::size_t>(skeleton.rootJoint) < jointNode.size()) {
			entry["skeleton"] = jointNode[static_cast<std::size_t>(skeleton.rootJoint)];
		}
		skinsJson.push_back(entry);
	}
	if (!skins.empty() && skinsJson.empty())
		report.lines.push_back("every skin was skipped: the mesh nodes carry no skin");
	const bool bindSkins = !skinsJson.empty();

	std::vector<std::string> meshNames;
	std::vector<int> meshNode(assets.meshes.size(), -1);
	for (std::size_t index = 0; index < assets.meshes.size(); ++index) {
		std::string error;
		std::optional<Lotte::Gfx::MeshData> mesh = loadMesh(assets.meshes[index], error);
		if (!mesh.has_value()) {
			report.error = error;
			return false;
		}
		const Lotte::Asset::MorphRecord* morph
			= morphs[index].has_value() ? &*morphs[index] : nullptr;
		document.meshes.push_back(
			meshJson(document, *mesh, materialList.size(), report, morph, bindSkins));
		const std::string name
			= mesh->name().empty() ? assets.meshes[index].stem().string() : mesh->name();
		meshNames.push_back(name);
		json node = { { "name", name }, { "mesh", static_cast<int>(index) } };
		if (bindSkins)
			node["skin"] = 0;
		nodes.push_back(node);
		meshNode[index] = static_cast<int>(nodes.size()) - 1;
	}
	if (document.meshes.empty()) {
		report.error = "no input mesh was given";
		return false;
	}

	json animations = json::array();
	for (const Lotte::Asset::ClipRecord& clip : clips) {
		json samplers = json::array();
		json channels = json::array();
		for (const Lotte::Asset::ClipTrack& track : clip.tracks) {
			const char* path = nullptr;
			std::size_t components = 0;
			bool weights = false;
			switch (track.path) {
			case Lotte::Asset::ClipPath::Translation:
				path = "translation";
				components = 3;
				break;
			case Lotte::Asset::ClipPath::Rotation:
				path = "rotation";
				components = 4;
				break;
			case Lotte::Asset::ClipPath::Scale:
				path = "scale";
				components = 3;
				break;
			case Lotte::Asset::ClipPath::Weights:
				path = "weights";
				weights = true;
				break;
			case Lotte::Asset::ClipPath::Visibility:
			default:
				report.lines.push_back("clip '" + clip.name + "': track '" + track.target
					+ "' has a path glTF cannot carry (dropped)");
				continue;
			}
			int node = -1;
			if (weights) {
				for (std::size_t index = 0; index < morphs.size(); ++index) {
					if (morphs[index].has_value() && morphs[index]->name == track.target) {
						node = meshNode[index];
						break;
					}
				}
			} else {
				const auto found = jointByName.find(track.target);
				if (found != jointByName.end())
					node = jointNode[static_cast<std::size_t>(found->second)];
			}
			if (node < 0) {
				report.lines.push_back("clip '" + clip.name + "': track target '" + track.target
					+ "' does not resolve in the exported nodes (dropped)");
				continue;
			}
			std::vector<float> times;
			std::vector<float> values;
			times.reserve(track.keys.size());
			for (const Lotte::Asset::ClipKey& key : track.keys) {
				times.push_back(key.time);
				if (weights) {
					for (const float weight : key.weights)
						values.push_back(weight);
				} else {
					for (std::size_t lane = 0; lane < components; ++lane)
						values.push_back(key.value[lane]);
				}
			}
			if (values.empty())
				continue;
			const int input = addFloatAccessor(document, times, 1, false, 0);
			const int output
				= addFloatAccessor(document, values, weights ? 1 : components, false, 0);
			samplers.push_back({ { "input", input },
								 { "output", output },
								 { "interpolation",
								   track.interpolation == Lotte::Asset::ClipInterpolation::Step
									   ? "STEP" : "LINEAR" } });
			channels.push_back({ { "sampler", static_cast<int>(samplers.size()) - 1 },
								 { "target", { { "node", node }, { "path", path } } } });
		}
		if (channels.empty()) {
			report.lines.push_back("clip '" + clip.name
				+ "' has no track glTF can carry (dropped)");
			continue;
		}
		animations.push_back(
			{ { "name", clip.name }, { "samplers", samplers }, { "channels", channels } });
	}

	alignBuffer(document);
	const fs::path binPath = output.parent_path() / (output.stem().string() + ".bin");
	if (!writeFileBytes(binPath, document.binary)) {
		report.error = "cannot write '" + binPath.string() + "'";
		return false;
	}

	json root = json::object();
	root["asset"] = { { "version", "2.0" }, { "generator", "MhLib AssetConverter" } };
	if (!document.extensionsUsed.empty()) {
		json used = json::array();
		for (const std::string& name : document.extensionsUsed)
			used.push_back(name);
		root["extensionsUsed"] = used;
	}
	root["scene"] = 0;
	std::vector<int> sceneRoots = skeletonRoots;
	for (const int node : meshNode) {
		if (node >= 0)
			sceneRoots.push_back(node);
	}
	root["nodes"] = nodes;
	root["scenes"] = json::array({ json { { "nodes", sceneRoots } } });
	root["meshes"] = document.meshes;
	if (!skinsJson.empty())
		root["skins"] = skinsJson;
	if (!animations.empty())
		root["animations"] = animations;
	if (!document.materials.empty())
		root["materials"] = document.materials;
	if (!document.textures.empty())
		root["textures"] = document.textures;
	if (!document.images.empty())
		root["images"] = document.images;
	if (!document.samplers.empty())
		root["samplers"] = document.samplers;
	root["bufferViews"] = document.bufferViews;
	root["accessors"] = document.accessors;
	root["buffers"] = json::array({ json { { "uri", binPath.filename().string() },
											{ "byteLength", document.binary.size() } } });

	std::ofstream stream(output, std::ios::binary | std::ios::trunc);
	if (!stream) {
		report.error = "cannot write '" + output.string() + "'";
		return false;
	}
	stream << root.dump(1, '\t') << '\n';
	if (!stream) {
		report.error = "cannot write '" + output.string() + "'";
		return false;
	}
	report.lines.push_back("wrote " + output.string() + " ("
		+ std::to_string(document.meshes.size()) + " mesh(es), "
		+ std::to_string(document.materials.size()) + " material(s), "
		+ std::to_string(skeleton.joints.size()) + " joint(s), "
		+ std::to_string(skinsJson.size()) + " skin(s), "
		+ std::to_string(animations.size()) + " animation(s))");
	report.lines.push_back("wrote " + binPath.string());
	return true;
}

bool toGltf(const std::vector<fs::path>& meshes, const fs::path& materials, const fs::path& output,
			ConversionReport& report)
{
	CanonicalAssets assets;
	assets.meshes = meshes;
	assets.materials = materials;
	return toGltf(assets, output, report);
}

} // namespace AssetConvert
