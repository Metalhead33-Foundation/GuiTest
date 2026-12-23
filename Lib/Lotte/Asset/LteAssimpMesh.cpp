#include <Lotte/Asset/LteAssimpMesh.hpp>
#include <assimp/mesh.h>
#include <algorithm>
#include <array>
#include <span>
#include <string>
#include <vector>

namespace Lotte {
namespace Asset {

namespace {

/// @brief One candidate influence of one vertex.
struct Influence {
	/// @brief Joint (bone) index.
	std::uint32_t joint = 0;
	/// @brief Weight of that joint.
	float weight = 0.0f;
};

/**
 * @brief Picks the strongest influences of one vertex.
 * @param candidates Every influence the bones declared for the vertex.
 * @param keep How many to keep.
 * @param joints Receives the joint indices.
 * @param weights Receives the weights, renormalised to sum to one.
 */
void pickInfluences(std::vector<Influence>& candidates, std::uint32_t keep,
					std::array<std::uint32_t, 4>& joints, std::array<float, 4>& weights)
{
	std::sort(candidates.begin(), candidates.end(),
			  [](const Influence& left, const Influence& right) {
				  return left.weight > right.weight;
			  });
	const std::size_t used = std::min<std::size_t>(candidates.size(), keep);
	float total = 0.0f;
	for (std::size_t index = 0; index < used; ++index) {
		joints[index] = candidates[index].joint;
		weights[index] = candidates[index].weight;
		total += candidates[index].weight;
	}
	if (total > 0.0f) {
		for (std::size_t index = 0; index < used; ++index)
			weights[index] /= total;
	} else {
		joints[0] = 0;
		weights[0] = 1.0f;
	}
}

} // namespace

Gfx::MeshData buildMesh(const aiMesh& mesh, std::uint32_t material,
						const AssimpMeshOptions& options)
{
	// --- which channels the source actually has -----------------------------------------
	Gfx::VertexLayoutBuilder builder;
	builder.with(Gfx::VertexChannel::Position, options.positionFormat);
	const bool hasNormals = mesh.HasNormals();
	const bool hasTangents = mesh.HasTangentsAndBitangents();
	const bool hasBones = mesh.HasBones();
	if (hasNormals)
		builder.with(Gfx::VertexChannel::Normal, options.normalFormat);
	if (hasTangents) {
		builder.with(Gfx::VertexChannel::Tangent, options.tangentFormat);
		builder.with(Gfx::VertexChannel::Bitangent, options.positionFormat);
	}
	for (unsigned set = 0; set < AI_MAX_NUMBER_OF_TEXTURECOORDS; ++set) {
		if (!mesh.HasTextureCoords(set))
			continue;
		builder.with(static_cast<Gfx::VertexChannel>(
						 static_cast<std::uint8_t>(Gfx::VertexChannel::TexCoord0) + set),
					 options.texCoordFormat);
	}
	for (unsigned set = 0; set < AI_MAX_NUMBER_OF_COLOR_SETS; ++set) {
		if (!mesh.HasVertexColors(set))
			continue;
		builder.with(static_cast<Gfx::VertexChannel>(
						 static_cast<std::uint8_t>(Gfx::VertexChannel::Colour0) + set),
					 options.colourFormat);
	}
	const std::uint32_t influenceCount
		= hasBones ? std::min<std::uint32_t>(options.maxInfluences, 4u) : 0u;
	if (influenceCount != 0) {
		builder.with(Gfx::VertexChannel::Joints0, options.jointsFormat);
		builder.with(Gfx::VertexChannel::Weights0, options.weightsFormat);
	}

	Gfx::MeshData data(builder.build());
	data.setName(std::string(mesh.mName.C_Str() ? mesh.mName.C_Str() : ""));

	float values[4] {};
	const auto write = [&](std::uint32_t index, Gfx::VertexChannel channel, std::size_t count) {
		data.setVertexChannel(index, channel, std::span<const float>(values, count));
	};
	for (unsigned vertex = 0; vertex < mesh.mNumVertices; ++vertex) {
		const std::uint32_t index = data.pushVertex();
		const aiVector3D& position = mesh.mVertices[vertex];
		values[0] = position.x;
		values[1] = position.y;
		values[2] = position.z;
		write(index, Gfx::VertexChannel::Position, 3);
		if (hasNormals) {
			const aiVector3D& normal = mesh.mNormals[vertex];
			values[0] = normal.x;
			values[1] = normal.y;
			values[2] = normal.z;
			write(index, Gfx::VertexChannel::Normal, 3);
		}
		if (hasTangents) {
			const aiVector3D& tangent = mesh.mTangents[vertex];
			values[0] = tangent.x;
			values[1] = tangent.y;
			values[2] = tangent.z;
			values[3] = 1.0f;
			write(index, Gfx::VertexChannel::Tangent, 4);
			const aiVector3D& bitangent = mesh.mBitangents[vertex];
			values[0] = bitangent.x;
			values[1] = bitangent.y;
			values[2] = bitangent.z;
			write(index, Gfx::VertexChannel::Bitangent, 3);
		}
		for (unsigned set = 0; set < AI_MAX_NUMBER_OF_TEXTURECOORDS; ++set) {
			if (!mesh.HasTextureCoords(set))
				continue;
			const aiVector3D& uv = mesh.mTextureCoords[set][vertex];
			values[0] = uv.x;
			values[1] = uv.y;
			write(index,
				  static_cast<Gfx::VertexChannel>(
					  static_cast<std::uint8_t>(Gfx::VertexChannel::TexCoord0) + set),
				  2);
		}
		for (unsigned set = 0; set < AI_MAX_NUMBER_OF_COLOR_SETS; ++set) {
			if (!mesh.HasVertexColors(set))
				continue;
			const aiColor4D& colour = mesh.mColors[set][vertex];
			values[0] = colour.r;
			values[1] = colour.g;
			values[2] = colour.b;
			values[3] = colour.a;
			write(index,
				  static_cast<Gfx::VertexChannel>(
					  static_cast<std::uint8_t>(Gfx::VertexChannel::Colour0) + set),
				  4);
		}
	}

	if (influenceCount != 0) {
		std::vector<std::vector<Influence>> perVertex(mesh.mNumVertices);
		for (unsigned bone = 0; bone < mesh.mNumBones; ++bone) {
			const aiBone* joint = mesh.mBones[bone];
			if (!joint)
				continue;
			for (unsigned weight = 0; weight < joint->mNumWeights; ++weight) {
				const aiVertexWeight& influence = joint->mWeights[weight];
				if (influence.mVertexId >= mesh.mNumVertices)
					continue;
				perVertex[influence.mVertexId].push_back(
					{ static_cast<std::uint32_t>(bone), influence.mWeight });
			}
		}
		for (unsigned vertex = 0; vertex < mesh.mNumVertices; ++vertex) {
			std::array<std::uint32_t, 4> joints { 0, 0, 0, 0 };
			std::array<float, 4> weights { 1.0f, 0.0f, 0.0f, 0.0f };
			pickInfluences(perVertex[vertex], influenceCount, joints, weights);
			float jointsAsFloats[4] {};
			for (std::size_t index = 0; index < 4; ++index)
				jointsAsFloats[index] = static_cast<float>(joints[index]);
			data.setVertexChannel(vertex, Gfx::VertexChannel::Joints0,
								  std::span<const float>(jointsAsFloats, 4));
			data.setVertexChannel(vertex, Gfx::VertexChannel::Weights0,
								  std::span<const float>(weights.data(), 4));
		}
	}

	// --- faces, fan-triangulated --------------------------------------------------------
	for (unsigned face = 0; face < mesh.mNumFaces; ++face) {
		const aiFace& triangle = mesh.mFaces[face];
		for (unsigned corner = 2; corner < triangle.mNumIndices; ++corner) {
			data.pushIndex(triangle.mIndices[0]);
			data.pushIndex(triangle.mIndices[corner - 1]);
			data.pushIndex(triangle.mIndices[corner]);
		}
	}

	Gfx::MeshSubmesh submesh;
	submesh.material = material;
	submesh.indexCount = data.indexCount();
	data.addSubmesh(submesh);
	return data;
}

Gfx::MeshData buildMesh(const aiMesh& mesh, const AssimpMeshOptions& options)
{
	return buildMesh(mesh, ~std::uint32_t(0), options);
}

} // namespace Asset
} // namespace Lotte

