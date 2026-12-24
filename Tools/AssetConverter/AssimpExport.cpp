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
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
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

/// @brief An Assimp row-vector matrix from a column-vector one (the transpose).
/// @param matrix Column-vector matrix.
/// @return The Assimp matrix.
aiMatrix4x4 assimpMatrix(const glm::mat4& matrix)
{
	aiMatrix4x4 result;
	for (int row = 0; row < 4; ++row) {
		for (int column = 0; column < 4; ++column)
			result[row][column] = matrix[column][row];
	}
	return result;
}

/// @brief The local transform a skeleton joint's rest pose describes.
/// @param joint Joint to compose.
/// @return `translate * rotate * scale`.
glm::mat4 restMatrix(const Lotte::Asset::SkeletonJoint& joint)
{
	return glm::translate(glm::mat4(1.0f), joint.restTranslation)
		* glm::mat4_cast(joint.restRotation)
		* glm::scale(glm::mat4(1.0f), joint.restScale);
}

} // namespace

bool toAssimp(const CanonicalAssets& assets, const fs::path& output, const std::string& formatId,
			  ConversionReport& report)
{
	std::vector<Lotte::Gfx::MeshData> loaded;
	loaded.reserve(assets.meshes.size());
	for (const fs::path& path : assets.meshes) {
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
	if (!assets.materials.empty()) {
		std::ifstream input(assets.materials);
		if (!input) {
			report.error = "cannot read '" + assets.materials.string() + "'";
			return false;
		}
		std::vector<Lotte::Material::ScriptDiagnostic> diagnostics;
		if (!Lotte::Material::parseSurfaceScripts(input, scripts, &diagnostics)) {
			report.error = "'" + assets.materials.string() + "' has "
				+ std::to_string(diagnostics.size()) + " diagnostic(s)";
			return false;
		}
	}

	Lotte::Asset::SkeletonRecord skeleton;
	if (!assets.skeleton.empty()) {
		std::string error;
		std::optional<Lotte::Asset::SkeletonRecord> loadedSkeleton
			= loadSkeleton(assets.skeleton, error);
		if (!loadedSkeleton.has_value()) {
			report.error = error;
			return false;
		}
		skeleton = std::move(*loadedSkeleton);
	}
	std::vector<Lotte::Asset::SkinRecord> skins;
	for (const fs::path& path : assets.skins) {
		std::string error;
		std::optional<Lotte::Asset::SkinRecord> loadedSkin = loadSkin(path, error);
		if (!loadedSkin.has_value()) {
			report.error = error;
			return false;
		}
		skins.push_back(std::move(*loadedSkin));
	}
	std::vector<Lotte::Asset::ClipRecord> clips;
	for (const fs::path& path : assets.clips) {
		std::string error;
		std::optional<Lotte::Asset::ClipRecord> loadedClip = loadClip(path, error);
		if (!loadedClip.has_value()) {
			report.error = error;
			return false;
		}
		clips.push_back(std::move(*loadedClip));
	}
	for (const fs::path& path : assets.morphs) {
		if (path.empty())
			continue;
		report.lines.push_back("morph record '" + path.string()
			+ "' was not exported: Assimp anim meshes are exporter-specific (skipped)");
	}

	std::unique_ptr<aiScene> scene(new aiScene());
	scene->mNumMeshes = static_cast<unsigned>(loaded.size());
	scene->mMeshes = new aiMesh*[loaded.size()];
	for (std::size_t index = 0; index < loaded.size(); ++index)
		scene->mMeshes[index] = buildAssimpMesh(loaded[index], scripts.size(), report);

	// The first skin's bones: each joint a bone whose offset is its inverse bind matrix, and the
	// per-vertex weights gathered from the mesh's JOINTS_0 / WEIGHTS_0 channels.
	if (!skins.empty()) {
		const Lotte::Asset::SkinRecord& skin = skins.front();
		for (std::size_t meshIndex = 0; meshIndex < loaded.size(); ++meshIndex) {
			aiMesh* target = scene->mMeshes[meshIndex];
			bool hasJoints = false;
			bool hasWeights = false;
			const std::vector<float> joints
				= channelValues(loaded[meshIndex], Lotte::Gfx::VertexChannel::Joints0, 4,
								hasJoints);
			const std::vector<float> weights
				= channelValues(loaded[meshIndex], Lotte::Gfx::VertexChannel::Weights0, 4,
								hasWeights);
			if (!hasJoints || !hasWeights) {
				report.lines.push_back("'" + loaded[meshIndex].name()
					+ "': no skinning channels, exported without bones");
				continue;
			}
			std::vector<std::vector<aiVertexWeight>> perBone(skin.joints.size());
			for (std::uint32_t vertex = 0; vertex < loaded[meshIndex].vertexCount(); ++vertex) {
				for (std::size_t lane = 0; lane < 4; ++lane) {
					const float weight = weights[vertex * 4 + lane];
					if (weight <= 0.0f)
						continue;
					const long joint = std::lround(joints[vertex * 4 + lane]);
					if (joint < 0 || static_cast<std::size_t>(joint) >= skin.joints.size())
						continue;
					aiVertexWeight entry;
					entry.mVertexId = vertex;
					entry.mWeight = weight;
					perBone[static_cast<std::size_t>(joint)].push_back(entry);
				}
			}
			target->mNumBones = static_cast<unsigned>(skin.joints.size());
			target->mBones = new aiBone*[skin.joints.size()];
			for (std::size_t bone = 0; bone < skin.joints.size(); ++bone) {
				aiBone* out = new aiBone();
				out->mName = aiString(skin.joints[bone]);
				out->mOffsetMatrix
					= assimpMatrix(skin.inverseBind(static_cast<std::uint32_t>(bone)));
				out->mNumWeights = static_cast<unsigned>(perBone[bone].size());
				out->mWeights = out->mNumWeights != 0
					? new aiVertexWeight[out->mNumWeights] : nullptr;
				for (std::size_t weight = 0; weight < perBone[bone].size(); ++weight)
					out->mWeights[weight] = perBone[bone][weight];
				target->mBones[bone] = out;
			}
		}
	}

	scene->mNumMaterials = static_cast<unsigned>(scripts.size());
	if (!scripts.empty()) {
		scene->mMaterials = new aiMaterial*[scripts.size()];
		for (std::size_t index = 0; index < scripts.size(); ++index)
			scene->mMaterials[index] = buildAssimpMaterial(scripts[index]);
	}

	// Nodes: the skeleton's root joints get the rest pose; each mesh hangs off the root node.
	scene->mRootNode = new aiNode();
	scene->mRootNode->mName = aiString("root");
	std::vector<aiNode*> topLevel;
	if (!skeleton.joints.empty()) {
		const auto buildJoint = [&](auto&& self, std::size_t index) -> aiNode* {
			aiNode* node = new aiNode();
			node->mName = aiString(skeleton.joints[index].name);
			node->mTransformation = assimpMatrix(restMatrix(skeleton.joints[index]));
			std::vector<std::size_t> children;
			for (std::size_t child = 0; child < skeleton.joints.size(); ++child) {
				if (skeleton.joints[child].parent == static_cast<std::int32_t>(index))
					children.push_back(child);
			}
			if (!children.empty()) {
				node->mNumChildren = static_cast<unsigned>(children.size());
				node->mChildren = new aiNode*[children.size()];
				for (std::size_t child = 0; child < children.size(); ++child)
					node->mChildren[child] = self(self, children[child]);
			}
			return node;
		};
		for (std::size_t index = 0; index < skeleton.joints.size(); ++index) {
			if (skeleton.joints[index].parent < 0)
				topLevel.push_back(buildJoint(buildJoint, index));
		}
	}
	for (std::size_t index = 0; index < loaded.size(); ++index) {
		aiNode* node = new aiNode();
		node->mName = scene->mMeshes[index]->mName;
		node->mNumMeshes = 1;
		node->mMeshes = new unsigned int[1];
		node->mMeshes[0] = static_cast<unsigned>(index);
		topLevel.push_back(node);
	}
	scene->mRootNode->mNumChildren = static_cast<unsigned>(topLevel.size());
	scene->mRootNode->mChildren = topLevel.empty() ? nullptr : new aiNode*[topLevel.size()];
	for (std::size_t index = 0; index < topLevel.size(); ++index)
		scene->mRootNode->mChildren[index] = topLevel[index];

	if (!clips.empty()) {
		scene->mNumAnimations = static_cast<unsigned>(clips.size());
		scene->mAnimations = new aiAnimation*[clips.size()];
		for (std::size_t index = 0; index < clips.size(); ++index) {
			const Lotte::Asset::ClipRecord& clip = clips[index];
			aiAnimation* animation = new aiAnimation();
			animation->mName = aiString(clip.name);
			animation->mDuration = clip.duration;
			animation->mTicksPerSecond = 1.0;
			std::vector<aiNodeAnim*> channels;
			for (const Lotte::Asset::ClipTrack& track : clip.tracks) {
				if (track.path == Lotte::Asset::ClipPath::Weights
					|| track.path == Lotte::Asset::ClipPath::Visibility) {
					report.lines.push_back("clip '" + clip.name + "': track '" + track.target
						+ "' has no Assimp channel kind (dropped)");
					continue;
				}
				aiNodeAnim* node = new aiNodeAnim();
				node->mNodeName = aiString(track.target);
				const unsigned count = static_cast<unsigned>(track.keys.size());
				if (track.path == Lotte::Asset::ClipPath::Rotation) {
					node->mNumRotationKeys = count;
					node->mRotationKeys = new aiQuatKey[count];
					for (unsigned key = 0; key < count; ++key) {
						const Lotte::Asset::ClipKey& source = track.keys[key];
						node->mRotationKeys[key].mTime = source.time;
						node->mRotationKeys[key].mValue = aiQuaternion(
							source.value[3], source.value[0], source.value[1], source.value[2]);
					}
				} else {
					const bool translation
						= track.path == Lotte::Asset::ClipPath::Translation;
					aiVectorKey* keys = new aiVectorKey[count];
					for (unsigned key = 0; key < count; ++key) {
						const Lotte::Asset::ClipKey& source = track.keys[key];
						keys[key].mTime = source.time;
						keys[key].mValue = aiVector3D(source.value[0], source.value[1],
													  source.value[2]);
					}
					if (translation) {
						node->mNumPositionKeys = count;
						node->mPositionKeys = keys;
					} else {
						node->mNumScalingKeys = count;
						node->mScalingKeys = keys;
					}
				}
				channels.push_back(node);
			}
			animation->mNumChannels = static_cast<unsigned>(channels.size());
			animation->mChannels = channels.empty() ? nullptr : new aiNodeAnim*[channels.size()];
			for (std::size_t channel = 0; channel < channels.size(); ++channel)
				animation->mChannels[channel] = channels[channel];
			scene->mAnimations[index] = animation;
		}
	}

	Assimp::Exporter exporter;
	const aiReturn status = exporter.Export(scene.get(), formatId.c_str(), output.string().c_str());
	if (status != aiReturn_SUCCESS) {
		report.error = "Assimp could not export '" + output.string() + "' as '" + formatId
			+ "': " + exporter.GetErrorString();
		return false;
	}
	report.lines.push_back("wrote " + output.string() + " (" + std::to_string(loaded.size())
		+ " mesh(es), " + std::to_string(skeleton.joints.size()) + " joint(s), "
		+ std::to_string(clips.size()) + " animation(s), format '" + formatId + "')");
	if (!scripts.empty())
		report.lines.push_back("Assimp formats do not carry the named texture slots or the PBR "
							   "extensions; only the base properties and the base-colour texture "
							   "were written");
	return true;
}

bool toAssimp(const std::vector<fs::path>& meshes, const fs::path& materials, const fs::path& output,
			  const std::string& formatId, ConversionReport& report)
{
	CanonicalAssets assets;
	assets.meshes = meshes;
	assets.materials = materials;
	return toAssimp(assets, output, formatId, report);
}

} // namespace AssetConvert
