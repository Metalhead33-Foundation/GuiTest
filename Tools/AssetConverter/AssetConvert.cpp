/**
 * @file AssetConvert.cpp
 * @brief The converter's core: material-script inversion, file plumbing and import.
 *
 * `toCanonical` is here; the two export directions live in their own translation units
 * (`GltfWrite.cpp`, `AssimpExport.cpp`) because they need a JSON writer and the Assimp
 * exporter respectively, and neither header should drag the other's dependency in.
 */
#include "AssetConvert.hpp"
#include <Assimp/LteAssimpMaterial.hpp>
#include <Assimp/LteAssimpMesh.hpp>
#include <Gltf/LteGltfIO.hpp>
#include <Gltf/LteGltfMesh.hpp>
#include <Lotte/GFX/LteMeshFormat.hpp>
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <assimp/Importer.hpp>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <glm/gtc/matrix_inverse.hpp>
#include <algorithm>
#include <cmath>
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
	script.customShader = material.customShader;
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
	// The four records of docs/ASSET_PIPELINE.md §2.3, built from the same document the meshes
	// came from, so a `.lskin`'s joint list is the name form of the `JOINTS_0` values in the
	// `.lmesh` files beside it.
	const ConvertedRecords records = gltfRecords(asset, meshes, report);
	return writeRecords(outputDirectory, stem, records, report);
}

/// @brief The world transform of every mesh in an Assimp scene, by mesh index.
/// @param scene Scene to walk.
/// @return One matrix per mesh; identity for a mesh no node references.
///
/// Assimp hands a mesh in its node's space (`aiMesh` carries no transform), so a source that
/// keeps its Z-up-to-Y-up conversion on the node tree - a MetaHuman FBX does - arrives lying on
/// its back unless the node's world transform is baked into the vertices. `world` is
/// `parent * node->mTransformation`, the order `aiMatrix4x4 * aiVector3D` uses.
std::vector<glm::mat4> meshWorldTransforms(const aiScene& scene)
{
	std::vector<glm::mat4> worlds(scene.mNumMeshes, glm::mat4(1.0f));
	std::vector<bool> seen(scene.mNumMeshes, false);
	const aiMatrix4x4 identity;
	const auto visit = [&](auto&& self, const aiNode& node, const aiMatrix4x4& parent) -> void {
		const aiMatrix4x4 world = parent * node.mTransformation;
		for (unsigned index = 0; index < node.mNumMeshes; ++index) {
			const unsigned mesh = node.mMeshes[index];
			if (mesh >= worlds.size() || seen[mesh])
				continue;
			seen[mesh] = true;
			glm::mat4 matrix(1.0f);
			for (int row = 0; row < 4; ++row) {
				for (int column = 0; column < 4; ++column)
					matrix[column][row] = world[row][column];
			}
			worlds[mesh] = matrix;
		}
		for (unsigned child = 0; child < node.mNumChildren; ++child) {
			if (node.mChildren[child] != nullptr)
				self(self, *node.mChildren[child], world);
		}
	};
	if (scene.mRootNode != nullptr)
		visit(visit, *scene.mRootNode, identity);
	return worlds;
}

/// @brief Whether a matrix is close enough to the identity to skip transforming by it.
/// @param matrix Matrix to test.
/// @return True when every element is within 1e-5 of the identity's.
bool isIdentityMatrix(const glm::mat4& matrix) noexcept
{
	for (glm::length_t column = 0; column < 4; ++column) {
		for (glm::length_t row = 0; row < 4; ++row) {
			if (std::abs(matrix[column][row] - (column == row ? 1.0f : 0.0f)) > 1e-5f)
				return false;
		}
	}
	return true;
}

/// @brief Applies a world transform to a built mesh's positions, normals and tangents in place.
/// @param mesh Mesh to transform.
/// @param world Column-vector world transform.
void transformMesh(Lotte::Gfx::MeshData& mesh, const glm::mat4& world)
{
	const glm::mat3 linear(world);
	const glm::mat3 normalMatrix = glm::transpose(glm::inverse(linear));
	float value[4] {};
	for (std::uint32_t vertex = 0; vertex < mesh.vertexCount(); ++vertex) {
		using Lotte::Gfx::VertexChannel;
		if (mesh.vertexChannel(vertex, VertexChannel::Position, std::span<float>(value, 3)) == 3) {
			const glm::vec3 position
				= glm::vec3(world * glm::vec4(value[0], value[1], value[2], 1.0f));
			const float moved[3] { position.x, position.y, position.z };
			mesh.setVertexChannel(vertex, VertexChannel::Position,
								  std::span<const float>(moved, 3));
		}
		if (mesh.vertexChannel(vertex, VertexChannel::Normal, std::span<float>(value, 3)) == 3) {
			glm::vec3 normal = normalMatrix * glm::vec3(value[0], value[1], value[2]);
			const float length = glm::length(normal);
			if (length > 1e-12f)
				normal /= length;
			const float rotated[3] { normal.x, normal.y, normal.z };
			mesh.setVertexChannel(vertex, VertexChannel::Normal,
								  std::span<const float>(rotated, 3));
		}
		if (mesh.vertexChannel(vertex, VertexChannel::Tangent, std::span<float>(value, 4)) >= 3) {
			glm::vec3 tangent = linear * glm::vec3(value[0], value[1], value[2]);
			const float length = glm::length(tangent);
			if (length > 1e-12f)
				tangent /= length;
			const float rotated[4] { tangent.x, tangent.y, tangent.z, value[3] };
			mesh.setVertexChannel(vertex, VertexChannel::Tangent,
								  std::span<const float>(rotated, 4));
		}
	}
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

	std::vector<Lotte::Gfx::MeshData> meshes;
	meshes.reserve(scene->mNumMeshes);
	const std::vector<glm::mat4> meshWorlds = meshWorldTransforms(*scene);
	for (unsigned index = 0; index < scene->mNumMeshes; ++index) {
		const aiMesh* sourceMesh = scene->mMeshes[index];
		Lotte::Gfx::MeshData mesh
			= Lotte::Asset::buildMesh(*sourceMesh, static_cast<std::uint32_t>(sourceMesh->mMaterialIndex));
		const std::string name = stem + "_" + std::to_string(index);
		mesh.setName(name);
		if (!isIdentityMatrix(meshWorlds[index])) {
			// The source keeps its orientation on the node tree (a Z-up MetaHuman FBX rotates -90
			// degrees about X on its nodes); a `.lmesh` has no node transform, so the world
			// transform is baked into the vertices here instead of being dropped.
			transformMesh(mesh, meshWorlds[index]);
			report.lines.push_back("mesh '" + name
				+ "': the scene node's world transform was baked into the vertices");
		}
		const fs::path file = outputDirectory / (name + ".lmesh");
		std::string error;
		if (!saveMesh(file, mesh, error)) {
			report.error = error;
			return false;
		}
		report.lines.push_back("wrote " + file.string() + " (" + name + ")");
		meshes.push_back(std::move(mesh));
	}
	const ConvertedRecords records = assimpRecords(*scene, meshes, meshWorlds, report);
	return writeRecords(outputDirectory, stem, records, report);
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
