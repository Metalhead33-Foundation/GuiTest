/**
 * @file AssetConvert.cpp
 * @brief The converter's core: material-script inversion, file plumbing and import.
 *
 * `toCanonical` is here; the two export directions live in their own translation units
 * (`GltfWrite.cpp`, `AssimpExport.cpp`) because they need a JSON writer and the Assimp
 * exporter respectively, and neither header should drag the other's dependency in.
 */
#include "AssetConvert.hpp"
#include <Lotte/Asset/LteAssimpMaterial.hpp>
#include <Lotte/Asset/LteAssimpMesh.hpp>
#include <Lotte/Asset/LteGltfIO.hpp>
#include <Lotte/Asset/LteGltfMesh.hpp>
#include <Lotte/GFX/LteMeshFormat.hpp>
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <assimp/Importer.hpp>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>
#include <system_error>

namespace AssetConvert {

namespace fs = std::filesystem;

namespace {

/// @brief Lower-case form of a path's extension without the dot.
std::string extensionOf(const fs::path& path)
{
	std::string extension = path.extension().string();
	if (!extension.empty() && extension.front() == '.')
		extension.erase(0, 1);
	std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char character) {
		return static_cast<char>(std::tolower(character));
	});
	return extension;
}

/// @brief Names the file an embedded image is extracted to.
/// @param stem Output name stem.
/// @param imageIndex Index of the image in the document.
/// @param mimeType Declared MIME type, for the extension.
/// @return The file name, relative to the output directory.
std::string extractedImageName(const std::string& stem, std::uint32_t imageIndex,
							   const std::string& mimeType)
{
	std::string extension = ".bin";
	if (mimeType == "image/png")
		extension = ".png";
	else if (mimeType == "image/jpeg")
		extension = ".jpg";
	return stem + "_image" + std::to_string(imageIndex) + extension;
}

} // namespace

// ---------------------------------------------------------------------------------------
// The material-script inverse
// ---------------------------------------------------------------------------------------

Lotte::Material::SurfaceScript surfaceScriptFromMaterial(
	const Lotte::Material::MaterialDescription& material)
{
	using namespace Lotte::Material;
	SurfaceScript script;
	script.name = material.name;
	script.surfaceFlags = material.surfaceFlags;
	script.legacy = material.legacy;
	script.state = material.state;
	script.stages = material.stages;
	script.sampler = material.samplerOverride;
	script.textures = material.textures;
	script.textureLayers = material.textureLayers;
	script.baseColourFactor = material.baseColourFactor;
	script.metallicFactor = material.metallicFactor;
	script.roughnessFactor = material.roughnessFactor;
	script.emissiveFactor = material.emissiveFactor;
	script.emissiveStrength = material.emissiveStrength;
	script.normalScale = material.normalScale;
	script.occlusionStrength = material.occlusionStrength;
	script.ambientColour = material.ambientColour;
	script.specularColour = material.specularColour;
	script.transparentColour = material.transparentColour;
	script.reflectiveColour = material.reflectiveColour;
	script.reflectivity = material.reflectivity;
	script.shininess = material.shininess;
	script.shininessStrength = material.shininessStrength;
	script.shadingModel = material.shadingModel;
	script.clearcoatFactor = material.clearcoatFactor;
	script.clearcoatRoughness = material.clearcoatRoughness;
	script.clearcoatNormalScale = material.clearcoatNormalScale;
	script.sheenColourFactor = material.sheenColourFactor;
	script.sheenRoughness = material.sheenRoughness;
	script.transmissionFactor = material.transmissionFactor;
	script.thicknessFactor = material.thicknessFactor;
	script.attenuationDistance = material.attenuationDistance;
	script.attenuationColour = material.attenuationColour;
	script.ior = material.ior;
	script.iridescenceFactor = material.iridescenceFactor;
	script.iridescenceIor = material.iridescenceIor;
	script.iridescenceThicknessMinimum = material.iridescenceThicknessMinimum;
	script.iridescenceThicknessMaximum = material.iridescenceThicknessMaximum;
	script.anisotropyStrength = material.anisotropyStrength;
	script.anisotropyRotation = material.anisotropyRotation;
	script.dispersion = material.dispersion;
	script.specularFactor = material.specularFactor;
	script.specularColourFactor = material.specularColourFactor;
	script.scatterStrength = material.scatterStrength;
	script.multiscatterColourFactor = material.multiscatterColourFactor;
	script.scatterAnisotropy = material.scatterAnisotropy;
	script.heightScale = material.heightScale;
	script.parallaxSilhouetteClip = material.parallaxSilhouetteClip;
	script.parallaxCurvedHorizon = material.parallaxCurvedHorizon;
	script.parallaxCurvature = material.parallaxCurvature;
	script.parallaxSelfShadow = material.parallaxSelfShadow;
	script.parallaxSteps = material.parallaxSteps;
	script.detailStrength = material.detail.strength;
	script.detailScale = material.detail.scale;
	script.detailQuality = material.detail.quality;
	script.macroStrength = material.macro.strength;
	script.macroScale = material.macro.scale;

	// The three fields `toMaterial` derives rather than copies.
	switch (material.alphaMode) {
	case AlphaMode::Blend:
		script.state.blend.enabled = true;
		script.state.alphaTest.enabled = false;
		break;
	case AlphaMode::Mask:
		script.state.blend.enabled = false;
		script.state.alphaTest.enabled = true;
		script.state.alphaTest.reference = material.alphaCutoff;
		break;
	case AlphaMode::Opaque:
	default:
		script.state.blend.enabled = false;
		script.state.alphaTest.enabled = false;
		break;
	}
	script.state.cull = material.doubleSided ? Kld::CullMode::NoCulling
											 : Kld::CullMode::Back;
	if (material.unlit)
		script.surfaceFlags |= surfaceFlag(SurfaceFlag::NoLighting);

	// `toMaterial` reads the normal and occlusion scales back out of the binding factor
	// when the slot is bound, so the factor has to carry them or the scale would be lost.
	const auto normalSlot = static_cast<std::size_t>(TextureSlot::Normal);
	if (script.textures[normalSlot].isBound())
		script.textures[normalSlot].factor = material.normalScale;
	const auto occlusionSlot = static_cast<std::size_t>(TextureSlot::Occlusion);
	if (script.textures[occlusionSlot].isBound())
		script.textures[occlusionSlot].factor = material.occlusionStrength;
	return script;
}

// ---------------------------------------------------------------------------------------
// File plumbing: `.lmesh` goes through the runtime's own reader and writer
// ---------------------------------------------------------------------------------------

std::vector<std::byte> readFileBytes(const fs::path& path)
{
	std::ifstream input(path, std::ios::binary);
	if (!input)
		return {};
	std::error_code sizeError;
	std::vector<std::byte> bytes(fs::file_size(path, sizeError));
	if (!bytes.empty())
		input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
	return input ? bytes : std::vector<std::byte> {};
}

bool writeFileBytes(const fs::path& path, std::span<const std::byte> bytes)
{
	if (path.has_parent_path()) {
		std::error_code ignored;
		fs::create_directories(path.parent_path(), ignored);
	}
	std::ofstream output(path, std::ios::binary | std::ios::trunc);
	if (!output)
		return false;
	if (!bytes.empty())
		output.write(reinterpret_cast<const char*>(bytes.data()),
					 static_cast<std::streamsize>(bytes.size()));
	return static_cast<bool>(output);
}

std::optional<Lotte::Gfx::MeshData> loadMesh(const fs::path& path, std::string& error)
{
	std::vector<std::byte> bytes = readFileBytes(path);
	if (bytes.empty()) {
		error = "cannot read '" + path.string() + "'";
		return std::nullopt;
	}
	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ, std::move(bytes));
	Lotte::Gfx::MeshReadResult result = Lotte::Gfx::readMesh(device);
	if (!result.ok() || !result.mesh.has_value()) {
		error = "'" + path.string() + "': " + result.message;
		return std::nullopt;
	}
	return std::move(result.mesh);
}

bool saveMesh(const fs::path& path, const Lotte::Gfx::MeshData& mesh, std::string& error)
{
	Euph::Io::MemoryDevice device(Elv::Io::Mode::WRITE);
	Lotte::Gfx::MeshWriteResult result = Lotte::Gfx::writeMesh(device, mesh);
	if (!result.ok()) {
		error = "'" + path.string() + "': " + result.message;
		return false;
	}
	std::vector<std::byte> bytes;
	device.yield(bytes);
	if (!writeFileBytes(path, bytes)) {
		error = "cannot write '" + path.string() + "'";
		return false;
	}
	return true;
}

// ---------------------------------------------------------------------------------------
// Import: glTF/GLB and Assimp into the canonical pair
// ---------------------------------------------------------------------------------------

namespace {

/// @brief Writes the `.lss` material table.
/// @param path File to write.
/// @param scripts Surfaces, in material-index order.
/// @param report Receives the "wrote" line.
/// @return True when the file was written.
bool writeScripts(const fs::path& path, std::span<const Lotte::Material::SurfaceScript> scripts,
				  ConversionReport& report)
{
	std::ostringstream text;
	Lotte::Material::writeSurfaceScripts(text, scripts);
	const std::string body = text.str();
	const auto bytes = std::span<const std::byte>(reinterpret_cast<const std::byte*>(body.data()),
												   body.size());
	if (!writeFileBytes(path, bytes)) {
		report.error = "cannot write '" + path.string() + "'";
		return false;
	}
	report.lines.push_back("wrote " + path.string() + " (" + std::to_string(scripts.size())
						   + " surface(s))");
	return true;
}

/// @brief Turns a glTF texture index into a path, extracting embedded images next to the output.
/// @param asset Imported document.
/// @param textureIndex Index the binding names.
/// @param outputDirectory Directory that receives extracted images.
/// @param stem Output name stem.
/// @param report Receives a line for every extraction and every dropped binding.
/// @return The path to write into the script, or an empty string when there is none.
std::string gltfTexturePath(const Lotte::Asset::GltfAsset& asset, std::uint32_t textureIndex,
							const fs::path& outputDirectory, const std::string& stem,
							ConversionReport& report)
{
	using namespace Lotte::Asset;
	const std::string label = "texture " + std::to_string(textureIndex);
	if (textureIndex >= asset.textures.size()) {
		report.lines.push_back(label + " is out of range: binding dropped");
		return {};
	}
	const GltfTexture& texture = asset.textures[textureIndex];
	if (texture.image >= asset.images.size()) {
		report.lines.push_back(label + " names no image: binding dropped");
		return {};
	}
	const GltfImage& image = asset.images[texture.image];
	if (image.source == GltfImageSource::File && !image.uri.empty())
		return image.uri;
	if (image.source == GltfImageSource::BufferView && image.bufferView < asset.bufferViews.size()) {
		const GltfBufferView& view = asset.bufferViews[image.bufferView];
		if (view.buffer < asset.buffers.size()) {
			const std::vector<std::byte>& buffer = asset.buffers[view.buffer];
			if (view.byteOffset + view.byteLength <= buffer.size()) {
				const std::string name = extractedImageName(stem, texture.image, image.mimeType);
				writeFileBytes(outputDirectory / name,
							   std::span<const std::byte>(buffer).subspan(
								   static_cast<std::size_t>(view.byteOffset),
								   static_cast<std::size_t>(view.byteLength)));
				report.lines.push_back(label + ": extracted embedded image "
									   + std::to_string(texture.image) + " -> " + name);
				return name;
			}
		}
	}
	report.lines.push_back(label + " has no file to reference: binding dropped");
	return {};
}

/// @brief Rewrites a script's bindings from asset texture indices to script-local paths.
/// @param script Script whose bindings are remapped in place.
/// @param pathOf Index to path; an empty string drops the binding.
template <typename PathOf>
void remapTextureBindings(Lotte::Material::SurfaceScript& script, const PathOf& pathOf)
{
	const auto remap = [&](Lotte::Material::TextureBinding& binding) {
		if (!binding.isBound())
			return;
		const std::string path = pathOf(binding.texture);
		binding.texture = path.empty() ? Lotte::Material::NoIndex : script.addTexturePath(path);
	};
	for (Lotte::Material::TextureBinding& binding : script.textures)
		remap(binding);
	for (Lotte::Material::TextureLayer& layer : script.textureLayers)
		remap(layer.binding);
}

/// @brief Converts a glTF 2.0 document.
bool importGltf(const fs::path& source, const fs::path& outputDirectory, ConversionReport& report)
{
	// fastgltf needs the document's directory to resolve external buffers; a bare file name
	// has no parent, so the importer is handed an absolute path.
	std::error_code pathError;
	const fs::path absolute = fs::absolute(source, pathError);
	const Lotte::Asset::GltfImportResult imported
		= Lotte::Asset::importGltfFile(pathError ? source : absolute);
	if (!imported.ok()) {
		report.error = "'" + source.string() + "': " + imported.message;
		return false;
	}
	const Lotte::Asset::GltfAsset& asset = imported.asset;
	const std::string stem = source.stem().string();

	std::vector<Lotte::Material::SurfaceScript> scripts;
	scripts.reserve(asset.materials.size());
	for (const Lotte::Material::MaterialDescription& material : asset.materials) {
		Lotte::Material::SurfaceScript script = surfaceScriptFromMaterial(material);
		remapTextureBindings(script, [&](std::uint32_t index) {
			return gltfTexturePath(asset, index, outputDirectory, stem, report);
		});
		scripts.push_back(std::move(script));
	}
	if (!writeScripts(outputDirectory / (stem + ".lss"), scripts, report))
		return false;

	std::string error;
	const std::vector<Lotte::Gfx::MeshData> meshes = Lotte::Asset::buildMeshes(asset, {}, &error);
	if (meshes.empty() && !error.empty()) {
		report.error = error;
		return false;
	}
	for (std::size_t index = 0; index < meshes.size(); ++index) {
		const fs::path file = outputDirectory / (stem + "_" + std::to_string(index) + ".lmesh");
		if (!saveMesh(file, meshes[index], error)) {
			report.error = error;
			return false;
		}
		report.lines.push_back("wrote " + file.string() + " (" + meshes[index].name() + ")");
	}
	if (asset.hasSkins())
		report.lines.push_back("skins were not converted: there is no canonical skeleton format yet");
	if (asset.hasAnimations())
		report.lines.push_back("animations were not converted: there is no canonical clip format yet");
	bool morphs = false;
	for (const Lotte::Asset::GltfMesh& mesh : asset.meshes) {
		for (const Lotte::Asset::GltfPrimitive& primitive : mesh.primitives)
			morphs = morphs || !primitive.targets.empty();
	}
	if (morphs)
		report.lines.push_back("morph targets were not converted: there is no canonical "
							   "morph-track format yet");
	return true;
}

/// @brief Converts one Assimp-readable file.
bool importAssimp(const fs::path& source, const fs::path& outputDirectory,
				  ConversionReport& report)
{
	Assimp::Importer importer;
	const aiScene* scene = importer.ReadFile(source.string(), aiProcess_Triangulate);
	if (scene == nullptr) {
		report.error = "Assimp could not read '" + source.string() + "': "
					   + importer.GetErrorString();
		return false;
	}
	const std::string stem = source.stem().string();
	std::vector<Lotte::Material::SurfaceScript> scripts;
	scripts.reserve(scene->mNumMaterials);
	for (unsigned index = 0; index < scene->mNumMaterials; ++index) {
		const Lotte::Asset::AssimpMaterialData data
			= Lotte::Asset::importAssimpMaterial(*scene->mMaterials[index]);
		Lotte::Material::SurfaceScript script = surfaceScriptFromMaterial(data.material);
		remapTextureBindings(script, [&](std::uint32_t texture) {
			return texture < data.texturePaths.size() ? data.texturePaths[texture] : std::string {};
		});
		scripts.push_back(std::move(script));
	}
	if (!writeScripts(outputDirectory / (stem + ".lss"), scripts, report))
		return false;

	for (unsigned index = 0; index < scene->mNumMeshes; ++index) {
		const aiMesh* sourceMesh = scene->mMeshes[index];
		Lotte::Gfx::MeshData mesh
			= Lotte::Asset::buildMesh(*sourceMesh, static_cast<std::uint32_t>(sourceMesh->mMaterialIndex));
		const std::string name = stem + "_" + std::to_string(index);
		mesh.setName(name);
		const fs::path file = outputDirectory / (name + ".lmesh");
		std::string error;
		if (!saveMesh(file, mesh, error)) {
			report.error = error;
			return false;
		}
		report.lines.push_back("wrote " + file.string() + " (" + name + ")");
	}
	return true;
}

} // namespace

bool toCanonical(const fs::path& source, const fs::path& outputDirectory, ConversionReport& report)
{
	const std::string extension = extensionOf(source);
	const bool gltf = extension == "gltf" || extension == "glb";
	std::error_code ignored;
	fs::create_directories(outputDirectory, ignored);
	return gltf ? importGltf(source, outputDirectory, report)
				: importAssimp(source, outputDirectory, report);
}

} // namespace AssetConvert
