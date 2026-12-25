/**
 * @file ProceduralMaterialGpuTests.cpp
 * @brief Packed procedural-material block, CPU reference parity, compute dispatch and the
 *        2D-to-3D material bridge.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Procedural/LteProceduralMaterialTextures.hpp>
#include <Procedural/LteProceduralMaterial.hpp>
#include <Procedural/LteProceduralMaterialEval.hpp>
#include <Lotte/Procedural/LteMaterialGpu.hpp>
#include <Procedural/LteMaterialLibrary.hpp>
#include <algorithm>
#include <vector>

namespace {

using namespace Lotte::Procedural;

void checkRecipe(const ProceduralMaterialParams& params, const SurfaceMaterial& direct,
		glm::fvec2 position, float distance)
{
	const MaterialSample expected = direct(position, distance);
	const MaterialSample actual = evaluateProceduralMaterial(params, position, distance);
	CHECK(actual.albedo == expected.albedo);
	CHECK(actual.micro == expected.micro);
	CHECK(actual.metal == expected.metal);
	CHECK(actual.shine == expected.shine);
	CHECK(actual.gloss == expected.gloss);
}

std::size_t countOps(const std::vector<Kld::GfxOp>& ops, Kld::Opcode opcode)
{
	return static_cast<std::size_t>(std::count_if(ops.begin(), ops.end(),
		[opcode](const Kld::GfxOp& op) { return op.opcode == opcode; }));
}

} // namespace

TEST_CASE("Packed procedural params reproduce every CPU material recipe",
		  "[procedural][materials][gpu]")
{
	const glm::fvec2 position(12.25f, 7.5f);
	const float distance = -4.0f;
	const WoodStyle wood = woodStyle(WoodSpecies::Oak, 42u);
	checkRecipe(proceduralParams(wood), woodMaterial(wood), position, distance);
	const MarbleStyle marble = marbleStyle(MarbleKind::Green, 11u);
	checkRecipe(proceduralParams(marble), marbleMaterial(marble), position, distance);
	const GraniteStyle granite = graniteStyle(GraniteKind::Dark, 5u);
	checkRecipe(proceduralParams(granite), graniteMaterial(granite), position, distance);
	MetalStyle metal = brushedSteelStyle(7u);
	metal.rustStrength = 0.8f;
	metal.rustWidth = 6.0f;
	ProceduralMaterialParams metalParams = proceduralParams(metal);
	metalParams.params3.x = distance;
	checkRecipe(metalParams, brushedMetalMaterial(metal), position, distance);
	const BrickStyle brick = brickStyle(9u);
	checkRecipe(proceduralParams(brick), brickMaterial(brick), position, distance);
	checkRecipe(proceduralParamsForSand(3u), sandMaterial(3u), position, distance);
	checkRecipe(proceduralParamsForSnow(4u), snowMaterial(4u), position, distance);
	checkRecipe(proceduralParamsForDirt(5u), dirtMaterial(5u), position, distance);
	checkRecipe(proceduralParamsForWater(6u), waterMaterial(6u), position, distance);
	checkRecipe(proceduralParamsForCloud(7u, 0.7f), cloudMaterial(7u, 0.7f), position, distance);
	checkRecipe(proceduralParamsForGalaxy(8u), galaxyMaterial(8u), position, distance);
}

TEST_CASE("Procedural samples pack, generate and bridge to MaterialDescription",
		  "[procedural][materials][bridge]")
{
	MaterialSample sample;
	sample.albedo = glm::fvec3(0.25f, 0.5f, 0.75f);
	sample.micro = 0.125f;
	sample.metal = 0.9f;
	sample.shine = 0.4f;
	sample.gloss = 32.0f;
	const ProceduralSample packed = packProceduralSample(sample);
	REQUIRE(packed.albedoMicro == glm::fvec4(0.25f, 0.5f, 0.75f, 0.125f));
	REQUIRE(packed.surface == glm::fvec4(0.9f, 0.4f, 32.0f, 0.0f));
	const MaterialSample unpacked = unpackProceduralSample(packed);
	CHECK(unpacked.albedo == sample.albedo);
	CHECK(unpacked.micro == sample.micro);
	CHECK(unpacked.metal == sample.metal);
	CHECK(unpacked.shine == sample.shine);
	CHECK(unpacked.gloss == sample.gloss);

	CHECK(Lotte::Material::glossToRoughness(1.0f) > Lotte::Material::glossToRoughness(100.0f));
	const WoodStyle wood = woodStyle(WoodSpecies::Oak, 3u);
	const ProceduralMaterialParams params = proceduralParams(wood);
	const Lotte::Material::MaterialDescription description =
		Lotte::Material::materialDescriptionFromProcedural(
		params, "oak", glm::fvec2(12.25f, 7.5f), -4.0f);
	CHECK(description.name == "oak");
	const MaterialSample direct = woodMaterial(wood)(glm::fvec2(12.25f, 7.5f), -4.0f);
	CHECK(description.baseColourFactor.r == Catch::Approx(direct.albedo.r));
	CHECK(description.metallicFactor == Catch::Approx(direct.metal));
	CHECK(description.roughnessFactor == Catch::Approx(Lotte::Material::glossToRoughness(direct.gloss)));

	const ProceduralMaterialParams small = withExtent(params, 4u, 3u);
	const std::vector<ProceduralSample> generated = generateProceduralSamples(small);
	REQUIRE(generated.size() == 12u);
	CHECK(generated[0].albedoMicro == packProceduralSample(
		evaluateProceduralMaterial(small, glm::fvec2(0.5f, 0.5f))).albedoMicro);
	CHECK(generateProceduralSamples(withExtent(params, 0u, 3u)).empty());
	CHECK(proceduralRecipeName(ProceduralRecipe::Wood) == "wood");
}

TEST_CASE("The procedural material compute pass records a bounded dispatch",
		  "[procedural][materials][gpu]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	CHECK_THROWS(ProceduralMaterialPass::create(factory, 0, 16));
	ProceduralMaterialPass pass = ProceduralMaterialPass::create(factory, 16, 8);
	REQUIRE(pass.isValid());
	CHECK(pass.outputBytes() == 16u * 8u * 32u);
	pass.record(commands, proceduralParams(woodStyle(WoodSpecies::Oak, 2u)));
	std::vector<Kld::GfxOp> ops;
	commands.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindComputePipeline) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindStorageBuffer) == 2u);
	const auto& shader = Lotte::Gfx::embeddedShader("procedural_material.comp");
	CHECK(shader.stage == Kld::ShaderStage::Compute);
}

TEST_CASE("The procedural sample buffer packs into forward material textures",
		  "[procedural][materials][gpu]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	CHECK_THROWS(Lotte::Gfx::ProceduralMaterialTextures::create(factory, 0, 16));
	Lotte::Gfx::ProceduralMaterialTextures textures =
		Lotte::Gfx::ProceduralMaterialTextures::create(factory, 16, 8);
	REQUIRE(textures.isValid());
	const Lotte::Gfx::MaterialTextureHandles handles = textures.handles();
	CHECK(handles.baseColour != 0);
	CHECK(handles.metallicRoughness != 0);
	CHECK(handles.normal != 0);
	CHECK(handles.occlusion != 0);
	CHECK(handles.emissive != 0);
	CHECK(handles.baseColour != handles.metallicRoughness);
	textures.recordPack(commands, 4242, 1.5f);
	std::vector<Kld::GfxOp> ops;
	commands.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindStorageImage) == 5u);
	CHECK(countOps(ops, Kld::Opcode::BindStorageBuffer) == 2u);
}

TEST_CASE("The procedural material cache reuses identical texture sets",
		  "[procedural][materials][gpu]")
{
	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	Lotte::Gfx::ProceduralMaterialCache cache;
	const ProceduralMaterialParams first = withExtent(proceduralParamsForSand(7u), 16u, 16u);
	Lotte::Gfx::ProceduralMaterialTextures& a = cache.acquire(factory, first);
	const Lotte::Gfx::MaterialTextureHandles handlesA = a.handles();
	Lotte::Gfx::ProceduralMaterialTextures& b = cache.acquire(factory, first);
	CHECK(&a == &b);
	CHECK(cache.size() == 1u);
	CHECK(b.handles().baseColour == handlesA.baseColour);
	const ProceduralMaterialParams second = withExtent(proceduralParamsForSand(8u), 16u, 16u);
	cache.acquire(factory, second);
	CHECK(cache.size() == 2u);
	const ProceduralMaterialParams invalid = withExtent(proceduralParamsForSand(9u), 0u, 16u);
	CHECK_THROWS(cache.acquire(factory, invalid));
	cache.clear();
	CHECK(cache.size() == 0u);
}

TEST_CASE("A custom SurfaceMaterial callback bakes into the procedural sample contract",
		"[procedural][materials][bake]")
{
	const Lotte::Procedural::SurfaceMaterial material = [](glm::fvec2 position, float distance) {
		Lotte::Procedural::MaterialSample sample;
		sample.albedo = glm::fvec3(position.x / 8.0f, position.y / 8.0f, distance);
		sample.micro = 0.25f;
		sample.metal = 0.5f;
		sample.shine = 0.75f;
		sample.gloss = 16.0f;
		return sample;
	};
	const std::vector<Lotte::Procedural::ProceduralSample> samples =
		Lotte::Procedural::bakeSurfaceMaterial(material, 4u, 2u, 0.5f);
	REQUIRE(samples.size() == 8u);
	const Lotte::Procedural::MaterialSample first =
		Lotte::Procedural::unpackProceduralSample(samples.front());
	CHECK(first.albedo.x == Catch::Approx(0.5f / 8.0f));
	CHECK(first.micro == Catch::Approx(0.25f));
	CHECK(first.metal == Catch::Approx(0.5f));
	CHECK(first.albedo.z == Catch::Approx(0.5f));
	CHECK(Lotte::Procedural::bakeSurfaceMaterial({}, 4u, 2u).empty());
	CHECK(Lotte::Procedural::bakeSurfaceMaterial(material, 0u, 2u).empty());
}

TEST_CASE("GPU terrain layers reproduce the CPU terrain blend", "[procedural][materials][terrain]")
{
	TerrainGpuParams params;
	params.blendWidth = 0.5f;
	params.layers.push_back({ proceduralParamsForSand(1u), 1.0f });
	params.layers.push_back({ proceduralParamsForDirt(2u), 10.0f });
	params.layers.push_back({ proceduralParamsForSnow(3u), 100.0f });
	const SurfaceMaterial sand = sandMaterial(1u);
	const SurfaceMaterial dirt = dirtMaterial(2u);
	const SurfaceMaterial snow = snowMaterial(3u);
	const std::vector<TerrainLayer> layers {
		{ 1.0f, sand }, { 10.0f, dirt }, { 100.0f, snow }
	};
	float height = 0.5f;
	const TerrainHeight elevation = [&height](glm::fvec2) { return height; };
	const SurfaceMaterial direct = terrainMaterial(elevation, layers, 0.5f);
	const glm::fvec2 position(12.5f, 7.5f);
	for (const float probe : { 0.5f, 1.25f, 5.0f, 50.0f, 1000.0f }) {
		height = probe;
		const MaterialSample expected = direct(position, 0.0f);
		const MaterialSample actual = unpackProceduralSample(
			evaluateTerrainPixel(params, probe, position));
		CHECK(actual.albedo == expected.albedo);
		CHECK(actual.micro == expected.micro);
		CHECK(actual.metal == expected.metal);
		CHECK(actual.shine == expected.shine);
		CHECK(actual.gloss == expected.gloss);
	}
	std::vector<float> elevationField { 0.5f, 1.25f, 5.0f, 50.0f };
	const std::vector<ProceduralSample> generated =
		generateTerrainSamples(params, elevationField, 2u, 2u);
	REQUIRE(generated.size() == 4u);
	CHECK(generated[1].albedoMicro ==
		evaluateTerrainPixel(params, 1.25f, glm::fvec2(1.5f, 0.5f)).albedoMicro);
	CHECK(generateTerrainSamples(params, elevationField, 8u, 1u).empty());

	Lotte::CommandBuffer commands;
	Lotte::Gfx::ResourceFactory factory(commands);
	CHECK_THROWS(TerrainMaterialPass::create(factory, 0, 8, 4));
	TerrainMaterialPass pass = TerrainMaterialPass::create(factory, 8, 4, 4);
	REQUIRE(pass.isValid());
	CHECK(pass.outputBytes() == 8u * 4u * 32u);
	const std::vector<float> passElevation(8u * 4u, 5.0f);
	pass.record(commands, params, passElevation);
	std::vector<Kld::GfxOp> ops;
	commands.getCommandBuffer().onWriteBuffer(
		[&ops](const auto& vec) { ops.assign(vec.begin(), vec.end()); });
	CHECK(countOps(ops, Kld::Opcode::DispatchCompute) == 1u);
	CHECK(countOps(ops, Kld::Opcode::BindStorageBuffer) == 5u);
	CHECK_THROWS(pass.record(commands, params, std::span<const float>(elevationField.data(), 2)));
}
