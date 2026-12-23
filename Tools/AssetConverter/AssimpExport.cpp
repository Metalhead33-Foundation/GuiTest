/**
 * @file AssimpExport.cpp
 * @brief The canonical-to-Assimp direction: `.lmesh` + `.lss` through Assimp's exporters.
 *
 * One `aiMesh` per `.lmesh`: positions, normals, the first texture-coordinate set and the
 * first colour set, with every submesh's indices as triangles. The material table becomes
 * one `aiMaterial` per surface, carrying the properties the reader in
 * `Lib/Lotte/Asset/LteAssimpMaterial.cpp` understands (name, diffuse/base colour, PBR
 * metallic and roughness, emissive, opacity, two-sidedness) and one texture reference.
 * Anything the chosen format cannot store (the PBR extensions, the named texture slots) is
 * reported, not silently assumed to have survived.
 */
#include "AssetConvert.hpp"
#include <assimp/Exporter.hpp>
#include <assimp/material.h>
#include <assimp/scene.h>
#include <Lotte/GFX/LteVertexFormat.hpp>
#include <fstream>
#include <memory>
#include <sstream>

namespace AssetConvert {

namespace {

namespace fs = std::filesystem;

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

/// @brief Whether the mesh carries a channel.
/// @param mesh Mesh to test.
/// @param channel Channel to test.
/// @return True when the first vertex reports the channel.
bool hasChannel(const Lotte::Gfx::MeshData& mesh, Lotte::Gfx::VertexChannel channel)
{
float scratch[4] {};
return mesh.vertexCount() > 0
   && mesh.vertexChannel(0, channel, std::span<float>(scratch, 4)) != 0;
}

/// @brief Builds the `aiMesh` for one `.lmesh`.
/// @param mesh Mesh to convert.
/// @param materialCount Size of the material table, for the range check.
/// @param report Receives the notes about dropped channels and several materials.
/// @return The Assimp mesh; never null.
aiMesh* buildAssimpMesh(const Lotte::Gfx::MeshData& mesh, std::size_t materialCount,
						ConversionReport& report)
{
	using Lotte::Gfx::VertexChannel;
	auto* out = new aiMesh();
	out->mName = mesh.name().empty() ? aiString("mesh") : aiString(mesh.name());
	out->mNumVertices = mesh.vertexCount();
	if (mesh.vertexCount() > 0) {
		bool present = false;
		const std::vector<float> positions = channelValues(mesh, VertexChannel::Position, 3, present);
		out->mVertices = new aiVector3D[mesh.vertexCount()];
		for (std::uint32_t vertex = 0; vertex < mesh.vertexCount(); ++vertex)
			out->mVertices[vertex] = aiVector3D(positions[vertex * 3], positions[vertex * 3 + 1],
												positions[vertex * 3 + 2]);
		if (hasChannel(mesh, VertexChannel::Normal)) {
			const std::vector<float> normals = channelValues(mesh, VertexChannel::Normal, 3, present);
			out->mNormals = new aiVector3D[mesh.vertexCount()];
			for (std::uint32_t vertex = 0; vertex < mesh.vertexCount(); ++vertex)
				out->mNormals[vertex] = aiVector3D(normals[vertex * 3], normals[vertex * 3 + 1],
												   normals[vertex * 3 + 2]);
		}
		if (hasChannel(mesh, VertexChannel::TexCoord0)) {
			const std::vector<float> uvs = channelValues(mesh, VertexChannel::TexCoord0, 2, present);
			out->mTextureCoords[0] = new aiVector3D[mesh.vertexCount()];
			out->mNumUVComponents[0] = 2;
			for (std::uint32_t vertex = 0; vertex < mesh.vertexCount(); ++vertex)
				out->mTextureCoords[0][vertex]
					= aiVector3D(uvs[vertex * 2], uvs[vertex * 2 + 1], 0.0f);
		}
		if (hasChannel(mesh, VertexChannel::Colour0)) {
			const std::vector<float> colours = channelValues(mesh, VertexChannel::Colour0, 4, present);
			out->mColors[0] = new aiColor4D[mesh.vertexCount()];
			for (std::uint32_t vertex = 0; vertex < mesh.vertexCount(); ++vertex)
				out->mColors[0][vertex] = aiColor4D(colours[vertex * 4], colours[vertex * 4 + 1],
													colours[vertex * 4 + 2], colours[vertex * 4 + 3]);
		}
	}

	std::vector<Lotte::Gfx::MeshSubmesh> ranges;
	if (mesh.submeshes().empty()) {
		Lotte::Gfx::MeshSubmesh whole;
		whole.indexOffset = 0;
		whole.indexCount = mesh.indexCount();
		whole.material = 0;
		if (whole.indexCount > 0)
			ranges.push_back(whole);
	} else {
		ranges.assign(mesh.submeshes().begin(), mesh.submeshes().end());
	}
	std::uint32_t faces = 0;
	for (const Lotte::Gfx::MeshSubmesh& range : ranges)
		faces += range.indexCount / 3;
	out->mNumFaces = faces;
	out->mFaces = faces > 0 ? new aiFace[faces] : nullptr;
	out->mPrimitiveTypes = aiPrimitiveType_TRIANGLE;

	std::uint32_t face = 0;
	std::uint32_t material = ~std::uint32_t(0);
	for (const Lotte::Gfx::MeshSubmesh& range : ranges) {
		if (material == ~std::uint32_t(0)) {
			material = range.material;
		} else if (material != range.material) {
			report.lines.push_back("'" + mesh.name() + "': submeshes use several materials; an "
								   "aiMesh holds one, so the first was used");
		}
		for (std::uint32_t index = 0; index + 2 < range.indexCount; index += 3) {
			aiFace& destination = out->mFaces[face];
			destination.mNumIndices = 3;
			destination.mIndices = new unsigned int[3];
			for (std::uint32_t corner = 0; corner < 3; ++corner) {
				const std::uint64_t source
					= static_cast<std::uint64_t>(range.indexOffset) + index + corner;
				const std::int64_t value
					= source < mesh.indices().size()
						  ? static_cast<std::int64_t>(mesh.indices()[source]) + range.vertexOffset
						  : 0;
				destination.mIndices[corner] = static_cast<unsigned int>(value < 0 ? 0 : value);
			}
			++face;
		}
	}
	out->mMaterialIndex = (material != ~std::uint32_t(0) && material < materialCount)
							  ? material
							  : 0;
	return out;
}

/// @brief Builds an `aiMaterial` from a `.lss` surface.
/// @param script Surface to convert.
/// @return The Assimp material; never null.
aiMaterial* buildAssimpMaterial(const Lotte::Material::SurfaceScript& script)
{
	using namespace Lotte::Material;
	const MaterialDescription m = toMaterial(script);
	auto* out = new aiMaterial();
	if (!m.name.empty()) {
		const aiString name(m.name);
		out->AddProperty(&name, AI_MATKEY_NAME);
	}
	const aiColor4D diffuse(m.baseColourFactor.r, m.baseColourFactor.g, m.baseColourFactor.b,
							m.baseColourFactor.a);
	out->AddProperty(&diffuse, 1, AI_MATKEY_COLOR_DIFFUSE);
	const aiColor3D emissive(m.emissiveFactor.r, m.emissiveFactor.g, m.emissiveFactor.b);
	out->AddProperty(&emissive, 1, AI_MATKEY_COLOR_EMISSIVE);
	out->AddProperty(&m.metallicFactor, 1, AI_MATKEY_METALLIC_FACTOR);
	out->AddProperty(&m.roughnessFactor, 1, AI_MATKEY_ROUGHNESS_FACTOR);
	if (m.doubleSided) {
		const int twoSided = 1;
		out->AddProperty(&twoSided, 1, AI_MATKEY_TWOSIDED);
	}
	const TextureBinding& base = m.textures[static_cast<std::size_t>(TextureSlot::BaseColour)];
	if (base.isBound() && base.texture < script.texturePaths.size()) {
		const aiString path(script.texturePaths[base.texture]);
		out->AddProperty(&path, AI_MATKEY_TEXTURE_DIFFUSE(0));
	}
	return out;
}

} // namespace

bool toAssimp(const std::vector<fs::path>& meshes, const fs::path& materials, const fs::path& output,
			  const std::string& formatId, ConversionReport& report)
{
	std::vector<Lotte::Gfx::MeshData> loaded;
	loaded.reserve(meshes.size());
	for (const fs::path& path : meshes) {
		std::string error;
		std::optional<Lotte::Gfx::MeshData> mesh = loadMesh(path, error);
		if (!mesh.has_value()) {
			report.error = error;
			return false;
		}
		loaded.push_back(std::move(*mesh));
	}
	if (loaded.empty()) {
		report.error = "no input mesh was given";
		return false;
	}

	std::vector<Lotte::Material::SurfaceScript> scripts;
	if (!materials.empty()) {
		std::ifstream input(materials);
		if (!input) {
			report.error = "cannot read '" + materials.string() + "'";
			return false;
		}
		std::vector<Lotte::Material::ScriptDiagnostic> diagnostics;
		if (!Lotte::Material::parseSurfaceScripts(input, scripts, &diagnostics)) {
			report.error = "'" + materials.string() + "' has "
						   + std::to_string(diagnostics.size()) + " diagnostic(s)";
			return false;
		}
	}

	std::unique_ptr<aiScene> scene(new aiScene());
	scene->mNumMeshes = static_cast<unsigned>(loaded.size());
	scene->mMeshes = new aiMesh*[loaded.size()];
	for (std::size_t index = 0; index < loaded.size(); ++index)
		scene->mMeshes[index] = buildAssimpMesh(loaded[index], scripts.size(), report);

	scene->mNumMaterials = static_cast<unsigned>(scripts.size());
	if (!scripts.empty()) {
		scene->mMaterials = new aiMaterial*[scripts.size()];
		for (std::size_t index = 0; index < scripts.size(); ++index)
			scene->mMaterials[index] = buildAssimpMaterial(scripts[index]);
	}
	scene->mRootNode = new aiNode();
	scene->mRootNode->mName = aiString("root");
	scene->mRootNode->mNumChildren = static_cast<unsigned>(loaded.size());
	scene->mRootNode->mChildren = new aiNode*[loaded.size()];
	for (std::size_t index = 0; index < loaded.size(); ++index) {
		aiNode* node = new aiNode();
		node->mName = scene->mMeshes[index]->mName;
		node->mNumMeshes = 1;
		node->mMeshes = new unsigned int[1];
		node->mMeshes[0] = static_cast<unsigned>(index);
		scene->mRootNode->mChildren[index] = node;
	}

	Assimp::Exporter exporter;
	const aiReturn status = exporter.Export(scene.get(), formatId.c_str(), output.string().c_str());
	if (status != aiReturn_SUCCESS) {
		report.error = "Assimp could not export '" + output.string() + "' as '" + formatId
					   + "': " + exporter.GetErrorString();
		return false;
	}
	report.lines.push_back("wrote " + output.string() + " (" + std::to_string(loaded.size())
						   + " mesh(es), format '" + formatId + "')");
	if (!scripts.empty())
		report.lines.push_back("Assimp formats do not carry the named texture slots or the PBR "
							   "extensions; only the base properties and the base-colour texture "
							   "were written");
	return true;
}

} // namespace AssetConvert
