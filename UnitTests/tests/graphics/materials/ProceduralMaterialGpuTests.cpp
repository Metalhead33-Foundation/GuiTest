/**
 * @file ProceduralMaterialGpuTests.cpp
 * @brief Packed procedural-material block, CPU reference parity, compute dispatch and the
 *        2D-to-3D material bridge.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/Material/LteProceduralMaterial.hpp>
#include <Lotte/Procedural/LteMaterialGpu.hpp>
#include <Lotte/Procedural/LteMaterialLibrary.hpp>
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
