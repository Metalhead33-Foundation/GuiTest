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
