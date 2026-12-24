/**
 * @file AssetConverterTests.cpp
 * @brief Checks the asset converter: the material-script inverse, the glTF writer and the
 *        canonical round trip (`docs/ASSET_PIPELINE.md` §3.1).
 *
 * The fixtures are built in code and written into a temporary directory: the converter's
 * contract is about files, so a check that never touches the disk would not test it, but a
 * check that reads a file committed to the repository would fail on a missing checkout.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include "AssetConvert.hpp"
#include <Lotte/Asset/LteGltfIO.hpp>
#include <Lotte/GFX/LteMeshFormat.hpp>
#include <Lotte/Material/LteSurfaceScript.hpp>
#include <assimp/scene.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

using AssetConvert::ConversionReport;
using Lotte::Gfx::MeshData;
using Lotte::Gfx::VertexChannel;
using Lotte::Gfx::VertexLayoutBuilder;

/// @brief One scratch directory per test, emptied before use.
/// @param name Directory name, unique per test case.
/// @return The directory path.
fs::path scratch(const char* name)
{
	const fs::path directory = fs::temp_directory_path() / name;
	std::error_code ignored;
	fs::remove_all(directory, ignored);
	fs::create_directories(directory, ignored);
	return directory;
}

/// @brief A triangle with positions, normals and one UV set, drawing material 0.
/// @return The mesh.
MeshData sampleMesh()
{
	MeshData mesh { VertexLayoutBuilder {}
						.with(VertexChannel::Position)
						.with(VertexChannel::Normal)
						.with(VertexChannel::TexCoord0)
						.build() };
	mesh.setName("sample");
	const float positions[3][3] { { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f } };
	const float normals[3][3] { { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f, 1.0f } };
	const float uvs[3][2] { { 0.0f, 0.0f }, { 1.0f, 0.0f }, { 0.0f, 1.0f } };
	for (int vertex = 0; vertex < 3; ++vertex) {
		const std::uint32_t index = mesh.pushVertex();
		REQUIRE(mesh.setVertexChannel(index, VertexChannel::Position, positions[vertex]));
		REQUIRE(mesh.setVertexChannel(index, VertexChannel::Normal, normals[vertex]));
		REQUIRE(mesh.setVertexChannel(index, VertexChannel::TexCoord0, uvs[vertex]));
	}
	mesh.openSubmesh(0);
	const std::uint32_t indices[3] { 0, 1, 2 };
	mesh.appendIndices(indices);
	mesh.closeSubmesh();
	return mesh;
}

/// @brief Whether the mesh carries a channel.
/// @param mesh Mesh to test.
/// @param channel Channel to test.
/// @return True when the first vertex reports the channel.
bool hasChannel(const MeshData& mesh, VertexChannel channel)
{
	float scratch[4] {};
	return mesh.vertexCount() > 0
		   && mesh.vertexChannel(0, channel, std::span<float>(scratch, 4)) != 0;
}

/// @brief Writes a one-surface `.lss` beside a mesh.
/// @param path File to write.
void writeMaterial(const fs::path& path)
{
	const std::string text = "paint\n{\n\tbaseColour 0.8 0.2 0.1 1\n\tmetallic 0.25\n"
							 "\troughness 0.6\n\temissive 1 0 0\n\temissiveStrength 3\n"
							 "\tcull none\n\tstage\n\t{\n\t}\n}\n";
	std::ofstream stream(path);
	REQUIRE(stream);
	stream << text;
}

} // namespace

TEST_CASE("The material-script inverse survives toMaterial", "[asset][converter]")
{
	using namespace Lotte::Material;
	SurfaceScript authored;
	authored.name = "paint";
	authored.baseColourFactor = { 0.8f, 0.2f, 0.1f, 0.5f };
	authored.metallicFactor = 0.25f;
	authored.roughnessFactor = 0.6f;
	authored.emissiveFactor = { 1.0f, 0.5f, 0.25f };
	authored.emissiveStrength = 3.0f;
	authored.state.blend.enabled = true;
	authored.state.cull = Kld::CullMode::NoCulling;

	const MaterialDescription material = toMaterial(authored, 0);
	const SurfaceScript back = AssetConvert::surfaceScriptFromMaterial(material);
	const MaterialDescription again = toMaterial(back, 0);
	CHECK(again.name == material.name);
	CHECK(material.alphaMode == AlphaMode::Blend);
	CHECK(again.alphaMode == AlphaMode::Blend);
	CHECK(again.doubleSided == material.doubleSided);
	CHECK(again.doubleSided);
	CHECK(again.baseColourFactor == material.baseColourFactor);
	CHECK(again.metallicFactor == material.metallicFactor);
	CHECK(again.roughnessFactor == material.roughnessFactor);
	CHECK(again.emissiveFactor == material.emissiveFactor);
	CHECK(again.emissiveStrength == material.emissiveStrength);

	// The mask path goes through `state.alphaTest`, which `toMaterial` reads back into
	// `alphaMode` and `alphaCutoff`.
	SurfaceScript masked;
	masked.name = "fence";
	masked.state.alphaTest.enabled = true;
	masked.state.alphaTest.reference = 0.35f;
	const MaterialDescription maskMaterial = toMaterial(masked, 0);
	REQUIRE(maskMaterial.alphaMode == AlphaMode::Mask);
	const SurfaceScript maskBack = AssetConvert::surfaceScriptFromMaterial(maskMaterial);
	const MaterialDescription maskAgain = toMaterial(maskBack, 0);
	CHECK(maskAgain.alphaMode == AlphaMode::Mask);
	CHECK(maskAgain.alphaCutoff == Catch::Approx(0.35f));
}

TEST_CASE("Canonical files become glTF and come back", "[asset][converter]")
{
	const fs::path directory = scratch("mhlib-asset-converter-gltf");
	const fs::path meshPath = directory / "sample.lmesh";
	const fs::path materialPath = directory / "sample.lss";
	std::string error;
	REQUIRE(AssetConvert::saveMesh(meshPath, sampleMesh(), error));
	writeMaterial(materialPath);

	const fs::path gltfPath = directory / "scene.gltf";
	ConversionReport toGltf;
	REQUIRE(AssetConvert::toGltf({ meshPath }, materialPath, gltfPath, toGltf));
	REQUIRE(fs::is_regular_file(gltfPath));
	REQUIRE(fs::is_regular_file(directory / "scene.bin"));

	const Lotte::Asset::GltfImportResult imported = Lotte::Asset::importGltfFile(gltfPath);
	REQUIRE(imported.ok());
	REQUIRE(imported.asset.meshes.size() == 1);
	REQUIRE(imported.asset.materials.size() == 1);
	CHECK(imported.asset.materials[0].name == "paint");
	CHECK(imported.asset.materials[0].baseColourFactor == glm::vec4(0.8f, 0.2f, 0.1f, 1.0f));
	CHECK(imported.asset.materials[0].metallicFactor == Catch::Approx(0.25f));
	CHECK(imported.asset.materials[0].roughnessFactor == Catch::Approx(0.6f));
	CHECK(imported.asset.materials[0].emissiveStrength == Catch::Approx(3.0f));
	CHECK(imported.asset.materials[0].doubleSided);

	const fs::path backDirectory = directory / "back";
	ConversionReport toCanonical;
	REQUIRE(AssetConvert::toCanonical(gltfPath, backDirectory, toCanonical));
	const fs::path backMesh = backDirectory / "scene_0.lmesh";
	REQUIRE(fs::is_regular_file(backMesh));
	const std::optional<MeshData> mesh = AssetConvert::loadMesh(backMesh, error);
	REQUIRE(mesh.has_value());
	CHECK(mesh->vertexCount() == 3);
	CHECK(mesh->indexCount() == 3);
	CHECK(hasChannel(*mesh, VertexChannel::Position));
	CHECK(hasChannel(*mesh, VertexChannel::Normal));
	CHECK(hasChannel(*mesh, VertexChannel::TexCoord0));
}

TEST_CASE("The converter exports through Assimp", "[asset][converter]")
{
	const fs::path directory = scratch("mhlib-asset-converter-assimp");
	const fs::path meshPath = directory / "sample.lmesh";
	const fs::path materialPath = directory / "sample.lss";
	std::string error;
	REQUIRE(AssetConvert::saveMesh(meshPath, sampleMesh(), error));
	writeMaterial(materialPath);

	const fs::path output = directory / "sample.obj";
	ConversionReport report;
	REQUIRE(AssetConvert::toAssimp({ meshPath }, materialPath, output, "obj", report));
	REQUIRE(fs::is_regular_file(output));
	CHECK(fs::file_size(output) > 0);
}

TEST_CASE("A rigged, morphed, animated character round-trips through the four records",
		  "[asset][converter][record]")
{
	const fs::path directory = scratch("mhlib-asset-converter-records");

	// One skinned mesh: two joints, one morph target, one clip.
	Lotte::Gfx::MeshData mesh { Lotte::Gfx::VertexLayoutBuilder {}
									.with(VertexChannel::Position)
									.with(VertexChannel::Normal)
									.with(VertexChannel::Joints0)
									.with(VertexChannel::Weights0)
									.build() };
	mesh.setName("body");
	const float positions[3][3] { { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f } };
	const float normals[3][3] { { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f, 1.0f } };
	for (int vertex = 0; vertex < 3; ++vertex) {
		const std::uint32_t index = mesh.pushVertex();
		REQUIRE(mesh.setVertexChannel(index, VertexChannel::Position, positions[vertex]));
		REQUIRE(mesh.setVertexChannel(index, VertexChannel::Normal, normals[vertex]));
		const float joints[4] { vertex == 2 ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f };
		const float weights[4] { 1.0f, 0.0f, 0.0f, 0.0f };
		REQUIRE(mesh.setVertexChannel(index, VertexChannel::Joints0, joints));
		REQUIRE(mesh.setVertexChannel(index, VertexChannel::Weights0, weights));
	}
	mesh.openSubmesh(0);
	const std::uint32_t indices[3] { 0, 1, 2 };
	mesh.appendIndices(indices);
	mesh.closeSubmesh();
	std::string error;
	const fs::path meshPath = directory / "body.lmesh";
	REQUIRE(AssetConvert::saveMesh(meshPath, mesh, error));

	Lotte::Asset::SkeletonRecord skeleton;
	skeleton.name = "rig";
	skeleton.rootJoint = 0;
	Lotte::Asset::SkeletonJoint root;
	root.name = "root";
	Lotte::Asset::SkeletonJoint tip;
	tip.name = "tip";
	tip.parent = 0;
	tip.restTranslation = glm::vec3(0.0f, 1.0f, 0.0f);
	skeleton.joints = { root, tip };
	Lotte::Asset::SkinRecord skin;
	skin.name = "bodySkin";
	skin.skeleton = "rig";
	skin.joints = { "root", "tip" };
	skin.inverseBindMatrices = {
		glm::mat4(1.0f),
		glm::inverse(glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 1.0f, 0.0f)))
	};
	Lotte::Asset::MorphRecord morph;
	morph.name = "body";
	morph.meshName = "body";
	morph.baseHash = Lotte::Asset::morphBaseHash(mesh);
	morph.set.setVertexCount(3);
	Lotte::Gfx::MorphTarget jaw;
	jaw.name = "jawOpen";
	jaw.positions = { glm::fvec3(0.0f), glm::fvec3(0.0f, -0.25f, 0.0f), glm::fvec3(0.0f) };
	morph.set.addTarget(jaw, 0.5f);
	Lotte::Asset::ClipRecord clip;
	clip.name = "wave";
	clip.duration = 1.0f;
	Lotte::Asset::ClipTrack rotation;
	rotation.target = "tip";
	rotation.path = Lotte::Asset::ClipPath::Rotation;
	Lotte::Asset::ClipKey first;
	first.time = 0.0f;
	first.value = { 0.0f, 0.0f, 0.0f, 1.0f };
	Lotte::Asset::ClipKey second;
	second.time = 1.0f;
	second.value = { 0.0f, 0.0f, 0.70710678f, 0.70710678f };
	rotation.keys = { first, second };
	clip.tracks.push_back(rotation);
	Lotte::Asset::ClipTrack weights;
	weights.target = "body";
	weights.path = Lotte::Asset::ClipPath::Weights;
	Lotte::Asset::ClipKey closed;
	closed.time = 0.0f;
	closed.weights = { 0.0f };
	Lotte::Asset::ClipKey open;
	open.time = 1.0f;
	open.weights = { 1.0f };
	weights.keys = { closed, open };
	clip.tracks.push_back(weights);

	const fs::path skeletonPath = directory / "rig.lskel";
	const fs::path skinPath = directory / "rig_skin0.lskin";
	const fs::path morphPath = directory / "body.lmorph";
	const fs::path clipPath = directory / "rig_clip0.lanim";
	REQUIRE(AssetConvert::saveSkeleton(skeletonPath, skeleton, error));
	REQUIRE(AssetConvert::saveSkin(skinPath, skin, error));
	REQUIRE(AssetConvert::saveMorph(morphPath, morph, error));
	REQUIRE(AssetConvert::saveClip(clipPath, clip, error));

	// Export to glTF and re-import it: joint nodes, the skin, the morph target (with its
	// `extras.targetNames` name) and the animation all come back.
	const fs::path gltfPath = directory / "character.gltf";
	AssetConvert::CanonicalAssets assets;
	assets.meshes = { meshPath };
	assets.skeleton = skeletonPath;
	assets.skins = { skinPath };
	assets.morphs = { morphPath };
	assets.clips = { clipPath };
	ConversionReport exportReport;
	REQUIRE(AssetConvert::toGltf(assets, gltfPath, exportReport));
	const Lotte::Asset::GltfImportResult imported = Lotte::Asset::importGltfFile(gltfPath);
	REQUIRE(imported.ok());
	REQUIRE(imported.asset.skins.size() == 1);
	CHECK(imported.asset.skins[0].joints.size() == 2);
	CHECK(imported.asset.skins[0].inverseBindMatrices != Lotte::Material::NoIndex);
	REQUIRE(imported.asset.meshes.size() == 1);
	REQUIRE(imported.asset.meshes[0].primitives.size() == 1);
	REQUIRE(imported.asset.meshes[0].primitives[0].targets.size() == 1);
	CHECK(imported.asset.meshes[0].primitives[0].targets[0].name == "jawOpen");
	REQUIRE(imported.asset.animationClips.size() == 1);
	CHECK(imported.asset.animationClips[0].channels.size() == 2);

	// And back to canonical: the four records carry the same facts.
	const fs::path back = directory / "back";
	ConversionReport importReport;
	REQUIRE(AssetConvert::toCanonical(gltfPath, back, importReport));
	const std::optional<Lotte::Asset::SkeletonRecord> backSkeleton
		= AssetConvert::loadSkeleton(back / "character.lskel", error);
	REQUIRE(backSkeleton.has_value());
	CHECK(backSkeleton->findJoint("root") >= 0);
	CHECK(backSkeleton->findJoint("tip") >= 0);
	CHECK(backSkeleton->joints.size() == 2);
	const std::optional<Lotte::Asset::SkinRecord> backSkin
		= AssetConvert::loadSkin(back / "character_skin0.lskin", error);
	REQUIRE(backSkin.has_value());
	CHECK(backSkin->joints == std::vector<std::string> { "root", "tip" });
	REQUIRE(backSkin->inverseBindMatrices.size() == 2);
	CHECK(backSkin->inverseBind(1)[3].y == Catch::Approx(-1.0f).margin(1e-4f));
	const std::optional<Lotte::Asset::MorphRecord> backMorph
		= AssetConvert::loadMorph(back / "character_0.lmorph", error);
	REQUIRE(backMorph.has_value());
	REQUIRE(backMorph->set.targetCount() == 1);
	CHECK(backMorph->set.targets()[0].name == "jawOpen");
	CHECK(backMorph->set.weight(0) == Catch::Approx(0.5f));
	CHECK(backMorph->baseHash != 0);
	const std::optional<Lotte::Asset::ClipRecord> backClip
		= AssetConvert::loadClip(back / "character_clip0.lanim", error);
	REQUIRE(backClip.has_value());
	REQUIRE(backClip->tracks.size() == 2);
	bool sawRotation = false;
	bool sawWeights = false;
	for (const Lotte::Asset::ClipTrack& track : backClip->tracks) {
		sawRotation = sawRotation
			|| (track.path == Lotte::Asset::ClipPath::Rotation && track.target == "tip");
		sawWeights = sawWeights
			|| (track.path == Lotte::Asset::ClipPath::Weights
				&& track.target == backMorph->name);
	}
	CHECK(sawRotation);
	CHECK(sawWeights);

	// The Assimp direction carries the node tree, the bones and the joint clip; its weight
	// tracks and the morph targets have no Assimp spelling and are reported, not guessed. The
	// gltf2 exporter is the one this Assimp build can write a skinned, animated scene with.
	const fs::path assimpPath = directory / "assimp_character.gltf";
	ConversionReport assimpReport;
	const bool assimpOk = AssetConvert::toAssimp(assets, assimpPath, "gltf2", assimpReport);
	INFO("assimp export error: " << assimpReport.error);
	REQUIRE(assimpOk);
	REQUIRE(fs::is_regular_file(assimpPath));
	const Lotte::Asset::GltfImportResult fromAssimp
		= Lotte::Asset::importGltfFile(assimpPath);
	REQUIRE(fromAssimp.ok());
	REQUIRE(fromAssimp.asset.skins.size() == 1);
	CHECK(fromAssimp.asset.skins[0].joints.size() == 2);
	REQUIRE_FALSE(fromAssimp.asset.animationClips.empty());

	// And the Assimp *import* half: an `.assbin` takes the Assimp path through `to-canonical`.
	const fs::path assbinPath = directory / "character.assbin";
	ConversionReport assbinReport;
	REQUIRE(AssetConvert::toAssimp(assets, assbinPath, "assbin", assbinReport));
	const fs::path assbinBack = directory / "assbin_back";
	ConversionReport assbinBackReport;
	REQUIRE(AssetConvert::toCanonical(assbinPath, assbinBack, assbinBackReport));
	const std::optional<Lotte::Asset::SkeletonRecord> assbinSkeleton
		= AssetConvert::loadSkeleton(assbinBack / "character.lskel", error);
	REQUIRE(assbinSkeleton.has_value());
	CHECK(assbinSkeleton->findJoint("root") >= 0);
	CHECK(assbinSkeleton->findJoint("tip") >= 0);
	const std::optional<Lotte::Asset::SkinRecord> assbinSkin
		= AssetConvert::loadSkin(assbinBack / "character_skin0.lskin", error);
	REQUIRE(assbinSkin.has_value());
	CHECK(assbinSkin->joints.size() == 2);
	REQUIRE(assbinSkin->inverseBindMatrices.size() == 2);
	const std::optional<Lotte::Asset::ClipRecord> assbinClip
		= AssetConvert::loadClip(assbinBack / "character_clip0.lanim", error);
	REQUIRE(assbinClip.has_value());
	REQUIRE_FALSE(assbinClip->tracks.empty());
}

TEST_CASE("An Assimp node rotation bakes into the morph targets too", "[asset][converter][record]")
{
	// An `aiScene` built by hand: the root node carries the -90 degree turn about X that a Z-up
	// MetaHuman FBX keeps on its node tree, and one mesh under it with one anim mesh whose
	// delta runs along the source's -Z (a jaw dropping in a Z-up file). `to-canonical` bakes the
	// node's world transform into the base vertices, so the delta must come out along -Y; left
	// unrotated, `jawOpen` pulled the chin backwards (`-Z`) instead of down.
	aiScene scene;
	aiNode* root = new aiNode();
	root->mName = aiString("root");
	root->mMeshes = new unsigned int[1] { 0 };
	root->mNumMeshes = 1;
	// Assimp multiplies `matrix * vector`, so (x, y, z) -> (x, z, -y) reads row-wise.
	root->mTransformation = aiMatrix4x4(1.0f, 0.0f, 0.0f, 0.0f,
										0.0f, 0.0f, 1.0f, 0.0f,
										0.0f, -1.0f, 0.0f, 0.0f,
										0.0f, 0.0f, 0.0f, 1.0f);
	scene.mRootNode = root;

	aiMesh* source = new aiMesh();
	source->mName = aiString("head");
	source->mNumVertices = 2;
	source->mVertices = new aiVector3D[2] { aiVector3D(0.0f, 0.0f, 0.0f),
											aiVector3D(0.0f, 1.0f, 0.0f) };
	aiAnimMesh* anim = new aiAnimMesh();
	anim->mName = aiString("jawOpen");
	anim->mNumVertices = 2;
	// The second vertex is the chin: it drops one unit along the source's -Z.
	anim->mVertices = new aiVector3D[2] { aiVector3D(0.0f, 0.0f, 0.0f),
										  aiVector3D(0.0f, 0.0f, -1.0f) };
	source->mAnimMeshes = new aiAnimMesh*[1] { anim };
	source->mNumAnimMeshes = 1;
	scene.mMeshes = new aiMesh*[1] { source };
	scene.mNumMeshes = 1;

	// The same turn as a column-vector matrix, written as its columns: the image of +Y is -Z
	// and the image of +Z is +Y.
	const glm::mat4 world(glm::vec4(1.0f, 0.0f, 0.0f, 0.0f), glm::vec4(0.0f, 0.0f, -1.0f, 0.0f),
						  glm::vec4(0.0f, 1.0f, 0.0f, 0.0f), glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
	std::vector<MeshData> meshes { sampleMesh() };
	const std::vector<glm::mat4> worlds { world };
	ConversionReport report;
	const AssetConvert::ConvertedRecords records
		= AssetConvert::assimpRecords(scene, meshes, worlds, report);
	REQUIRE(records.morphs.size() == 1u);
	REQUIRE(records.morphs[0].has_value());
	const std::span<const Lotte::Gfx::MorphTarget> targets = records.morphs[0]->set.targets();
	REQUIRE(targets.size() == 1u);
	CHECK(targets[0].name == "jawOpen");
	REQUIRE(targets[0].positions.size() == 2u);
	// The source delta (0, -1, -1) turned into the world frame is (0, -1, 1): the chin drops.
	CHECK(targets[0].positions[1].y == Catch::Approx(-1.0f));
	CHECK(targets[0].positions[1].z == Catch::Approx(1.0f));
}

TEST_CASE("A viseme track expands against a map into a .lanim clip", "[asset][converter][viseme]")
{
	const fs::path directory = scratch("mhlib-asset-converter-visemes");

	// A two-target morph record: the weight vector the expansion must size and order.
	Lotte::Asset::MorphRecord morph;
	morph.name = "face";
	morph.meshName = "face";
	morph.set.setVertexCount(2);
	Lotte::Gfx::MorphTarget jaw;
	jaw.name = "jawOpen";
	jaw.positions = { glm::fvec3(0.0f), glm::fvec3(0.0f) };
	morph.set.addTarget(jaw, 0.0f);
	Lotte::Gfx::MorphTarget close;
	close.name = "mouthClose";
	close.positions = { glm::fvec3(0.0f), glm::fvec3(0.0f) };
	morph.set.addTarget(close, 0.0f);
	const fs::path morphPath = directory / "face.lmorph";
	std::string error;
	REQUIRE(AssetConvert::saveMorph(morphPath, morph, error));

	// A four-key track, the shape `Tools/VoiceAnalyser` writes.
	Lotte::Asset::VisemeTrack track;
	track.name = "line_01";
	track.audioAsset = "line_01.mp3";
	track.duration = 0.12f;
	track.vocabulary = { "sil", "M", "AA" };
	track.keys = { { 0.02f, "sil", 0.0f }, { 0.06f, "AA", 1.0f }, { 0.10f, "M", 0.5f },
				   { 0.14f, "AA", 0.5f } };
	const fs::path trackPath = directory / "line_01.lvis";
	REQUIRE(AssetConvert::saveVisemeTrack(trackPath, track, error));

	const fs::path mapPath = directory / "face.lvmap";
	{
		std::ofstream stream(mapPath);
		REQUIRE(stream);
		stream << "face \"face\"\n"
				  "viseme \"AA\"\n{\n\tjawOpen 0.8;\n}\n"
				  "viseme \"M\"\n{\n\tmouthClose 0.6;\n}\n";
	}

	const fs::path clipPath = directory / "line_01_face.lanim";
	ConversionReport report;
	REQUIRE(AssetConvert::expandVisemes(trackPath, mapPath, morphPath, clipPath, "line_01_face",
										report));
	const std::optional<Lotte::Asset::ClipRecord> clip = AssetConvert::loadClip(clipPath, error);
	REQUIRE(clip.has_value());
	CHECK(clip->name == "line_01_face");
	REQUIRE(clip->tracks.size() == 1);
	const Lotte::Asset::ClipTrack& weights = clip->tracks[0];
	CHECK(weights.target == "face");
	CHECK(weights.path == Lotte::Asset::ClipPath::Weights);
	REQUIRE(weights.keys.size() == 4);
	// The raw shapes are 0, jawOpen 0.8, mouthClose 0.3 and jawOpen 0.4. The expansion adds a
	// `[0.15, 0.70, 0.15]` shoulder to the keys beside each shape (zero outside the clip) and
	// never lowers a key, so the peaks stay and each shape reaches 15 % into its neighbours.
	CHECK(weights.keys[0].weights[0] == Catch::Approx(0.12f));
	CHECK(weights.keys[0].weights[1] == Catch::Approx(0.0f));
	CHECK(weights.keys[1].weights[0] == Catch::Approx(0.8f));
	CHECK(weights.keys[1].weights[1] == Catch::Approx(0.045f));
	CHECK(weights.keys[2].weights[0] == Catch::Approx(0.18f));
	CHECK(weights.keys[2].weights[1] == Catch::Approx(0.3f));
	CHECK(weights.keys[3].weights[0] == Catch::Approx(0.4f));
	CHECK(weights.keys[3].weights[1] == Catch::Approx(0.045f));
	CHECK(clip->duration == Catch::Approx(0.14f));

	// A malformed map is a reported error with the line number, not a silent empty clip.
	const fs::path brokenMap = directory / "broken.lvmap";
	{
		std::ofstream stream(brokenMap);
		stream << "face \"face\"\nviseme \"AA\" { jawOpen; }\n";
	}
	ConversionReport broken;
	CHECK_FALSE(AssetConvert::expandVisemes(trackPath, brokenMap, morphPath,
											directory / "broken.lanim", "", broken));
	CHECK(broken.error.find("broken.lvmap") != std::string::npos);
}
