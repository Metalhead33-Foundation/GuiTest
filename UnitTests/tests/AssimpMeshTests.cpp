/**
 * @file AssimpMeshTests.cpp
 * @brief Checks `aiMesh` to `MeshData`: channels, fan triangulation and the influence cap.
 *
 * The interesting part is not the copy - it is the two places Assimp's model differs from
 * ours: `aiBone` is a per-bone sparse list that has to be inverted into per-vertex
 * influences, and a face may have more than three indices. Both are pinned here on meshes
 * built in memory, so the test needs no asset file.
 */
#include <assimp/material.h>
#include <assimp/mesh.h>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Asset/LteAssimpMesh.hpp>
#include <string>

namespace {

using Lotte::Gfx::MeshData;
using Lotte::Gfx::VertexChannel;

} // namespace

TEST_CASE("An aiMesh becomes a channel-described mesh", "[mesh][assimp]")
{
	aiMesh mesh;
	mesh.mNumVertices = 3;
	mesh.mVertices = new aiVector3D[3] { { 0.0f, 0.0f, 0.0f },
										 { 1.0f, 0.0f, 0.0f },
										 { 0.0f, 1.0f, 0.0f } };
	mesh.mNormals = new aiVector3D[3] { { 0.0f, 0.0f, 1.0f },
										 { 0.0f, 0.0f, 1.0f },
										 { 0.0f, 0.0f, 1.0f } };
	mesh.mTextureCoords[0] = new aiVector3D[3] { { 0.0f, 0.0f, 0.0f },
												 { 1.0f, 0.0f, 0.0f },
												 { 0.0f, 1.0f, 0.0f } };
	mesh.mNumUVComponents[0] = 2;
	mesh.mNumFaces = 1;
	mesh.mFaces = new aiFace[1];
	mesh.mFaces[0].mNumIndices = 3;
	mesh.mFaces[0].mIndices = new unsigned int[3] { 0, 1, 2 };
	mesh.mName.Set("triangle");

	const MeshData built = Lotte::Asset::buildMesh(mesh, 7);
	CHECK(built.name() == "triangle");
	CHECK(built.vertexCount() == 3);
	CHECK(built.indexCount() == 3);
	REQUIRE(built.submeshes().size() == 1);
	CHECK(built.submeshes()[0].material == 7);

	float out[4] {};
	REQUIRE(built.vertexChannel(1, VertexChannel::Position, out) == 3);
	CHECK(out[0] == Catch::Approx(1.0f));
	REQUIRE(built.vertexChannel(0, VertexChannel::Normal, out) == 3);
	CHECK(out[2] == Catch::Approx(1.0f));
	REQUIRE(built.vertexChannel(2, VertexChannel::TexCoord0, out) == 2);
	CHECK(out[1] == Catch::Approx(1.0f));

	// No bones: no skinning channels at all, because a zeroed one would read as
	// "joint 0, weight 1" and deform the mesh.
	CHECK(built.vertexChannel(0, VertexChannel::Joints0, out) == 0);
	CHECK(built.vertexChannel(0, VertexChannel::Weights0, out) == 0);
}

TEST_CASE("A quad face is fan-triangulated", "[mesh][assimp]")
{
	aiMesh mesh;
	mesh.mNumVertices = 4;
	mesh.mVertices = new aiVector3D[4] { { 0.0f, 0.0f, 0.0f },
										 { 1.0f, 0.0f, 0.0f },
										 { 1.0f, 1.0f, 0.0f },
										 { 0.0f, 1.0f, 0.0f } };
	mesh.mNumFaces = 1;
	mesh.mFaces = new aiFace[1];
	mesh.mFaces[0].mNumIndices = 4;
	mesh.mFaces[0].mIndices = new unsigned int[4] { 0, 1, 2, 3 };

	const MeshData built = Lotte::Asset::buildMesh(mesh, 0);
	CHECK(built.vertexCount() == 4);
	CHECK(built.indexCount() == 6);
	REQUIRE(built.indices().size() == 6);
	CHECK(built.indices()[0] == 0);
	CHECK(built.indices()[1] == 1);
	CHECK(built.indices()[2] == 2);
	CHECK(built.indices()[3] == 0);
	CHECK(built.indices()[4] == 2);
	CHECK(built.indices()[5] == 3);
}

TEST_CASE("Bone weights become joint channels, capped and renormalised", "[mesh][assimp]")
{
	aiMesh mesh;
	mesh.mNumVertices = 1;
	mesh.mVertices = new aiVector3D[1] { { 0.0f, 0.0f, 0.0f } };
	mesh.mNumFaces = 0;
	mesh.mNumBones = 5;
	mesh.mBones = new aiBone*[5];
	const float weights[5] { 0.1f, 0.2f, 0.3f, 0.25f, 0.15f };
	for (unsigned bone = 0; bone < 5; ++bone) {
		auto* joint = new aiBone();
		joint->mName.Set(("joint" + std::to_string(bone)).c_str());
		joint->mNumWeights = 1;
		joint->mWeights = new aiVertexWeight[1];
		joint->mWeights[0].mVertexId = 0;
		joint->mWeights[0].mWeight = weights[bone];
		mesh.mBones[bone] = joint;
	}

	const MeshData built = Lotte::Asset::buildMesh(mesh, 0);
	float out[4] {};
	REQUIRE(built.vertexChannel(0, VertexChannel::Joints0, out) == 4);
	// Strongest four, in descending order: bone 2 (0.3), 3 (0.25), 1 (0.2), 4 (0.15).
	CHECK(out[0] == Catch::Approx(2.0f));
	CHECK(out[1] == Catch::Approx(3.0f));
	CHECK(out[2] == Catch::Approx(1.0f));
	CHECK(out[3] == Catch::Approx(4.0f));

	// The dropped 0.1 is redistributed: the kept four sum to 0.9 and are renormalised.
	REQUIRE(built.vertexChannel(0, VertexChannel::Weights0, out) == 4);
	CHECK(out[0] == Catch::Approx(0.3f / 0.9f).margin(0.01f));
	CHECK(out[1] == Catch::Approx(0.25f / 0.9f).margin(0.01f));
	CHECK(out[2] == Catch::Approx(0.2f / 0.9f).margin(0.01f));
	CHECK(out[3] == Catch::Approx(0.15f / 0.9f).margin(0.01f));
	CHECK(out[0] + out[1] + out[2] + out[3] == Catch::Approx(1.0f).margin(0.02f));
}
