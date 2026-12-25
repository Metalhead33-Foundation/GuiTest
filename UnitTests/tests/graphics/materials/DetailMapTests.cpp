/**
 * @file DetailMapTests.cpp
 * @brief The detail layer end to end: CPU seam, material model, `.lss`, forward packing.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteForwardPass.hpp>
#include <Lotte/Material/LteDetail.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>
#include <Lotte/Material/LteSurfaceScript.hpp>
#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace Lotte::Material;

/** @brief Parses @p text and returns the surfaces. */
std::vector<SurfaceScript> parseAll(const std::string& text,
	std::vector<ScriptDiagnostic>* diagnostics = nullptr)
{
	std::istringstream input(text);
	std::vector<SurfaceScript> scripts;
	std::vector<ScriptDiagnostic> local;
	parseSurfaceScripts(input, scripts, &local);
	if (diagnostics != nullptr) {
		*diagnostics = local;
	}
	return scripts;
}

/** @brief Writes @p scripts in canonical `.lss` form. */
std::string writeAll(const std::vector<SurfaceScript>& scripts)
{
	std::ostringstream output;
	writeSurfaceScripts(output, scripts);
	return output.str();
}

} // namespace

TEST_CASE("The detail layer's slot, feature and CPU formula are consistent", "[detail][material]")
{
	// 28 slots plus `TextureSlot::DetailNormal` (§5.1), which shares the detail unit.
	CHECK(Lotte::Material::TextureSlotCount == 29);
	CHECK(Lotte::Material::MaterialUniformSlotCount == 20);
	CHECK(static_cast<std::uint8_t>(TextureSlot::Detail) == 19u);
	CHECK(textureSlotName(TextureSlot::Detail) == "detail");
	TextureSlot slot = TextureSlot::BaseColour;
	REQUIRE(parseTextureSlot("detail", slot));
	CHECK(slot == TextureSlot::Detail);
	CHECK(textureSlotChannelContract(TextureSlot::Detail).find("identity")
		!= std::string_view::npos);

	CHECK(materialFeatureName(MaterialFeature::Detail) == "detail");
	MaterialFeature feature = MaterialFeature::Clearcoat;
	REQUIRE(parseMaterialFeature("detail", feature));
	CHECK(feature == MaterialFeature::Detail);
	CHECK((kAllMaterialFeatures & static_cast<MaterialFeatures>(MaterialFeature::Detail)) != 0u);

	// Defaults and the feature gate: the bit is only in play when a texture is bound and the
	// strength is non-zero.
	MaterialDescription material;
	CHECK(material.detail.strength == 0.5f);
	CHECK(material.detail.scale == 8.0f);
	CHECK_FALSE(material.has(MaterialFeature::Detail));
	material.textures[static_cast<std::size_t>(TextureSlot::Detail)].texture = 3;
	CHECK(material.has(MaterialFeature::Detail));
	material.detail.strength = 0.0f;
	CHECK_FALSE(material.has(MaterialFeature::Detail));

	// CPU seam: tiling coordinates and the neutral-preserving multiply.
	DetailSettings settings;
	settings.strength = 0.75f;
	settings.scale = 8.0f;
	CHECK(detailUv(glm::fvec2(0.25f, 0.5f), settings) == glm::fvec2(2.0f, 4.0f));
	const glm::fvec3 base(0.4f, 0.6f, 0.8f);
	CHECK(blendDetail(base, glm::fvec3(1.0f), settings) == base);
	const glm::fvec3 blended = blendDetail(base, glm::fvec3(0.5f), settings);
	CHECK(blended.x == Catch::Approx(0.4f * (1.0f - 0.375f)));
	// Strength is clamped both ways; detail is clamped to non-negative.
	settings.strength = 2.0f;
	CHECK(blendDetail(base, glm::fvec3(0.5f), settings).x == Catch::Approx(0.2f));
	settings.strength = -1.0f;
	CHECK(blendDetail(base, glm::fvec3(0.5f), settings) == base);
	settings.strength = 1.0f;
	CHECK(blendDetail(base, glm::fvec3(-1.0f), settings) == glm::fvec3(0.0f));
}

TEST_CASE("The .lss detail directive fills the slot, converts and round-trips",
	"[detail][surface]")
{
	const std::vector<SurfaceScript> basic = parseAll(R"lss(stone
{
    detail "textures/stone_detail.tga" 12 0.75
}
)lss");
	REQUIRE(basic.size() == 1);
	const SurfaceScript& script = basic.front();
	const TextureBinding& binding = script.textures[static_cast<std::size_t>(TextureSlot::Detail)];
	REQUIRE(binding.isBound());
	CHECK(script.texturePaths[binding.texture] == "textures/stone_detail.tga");
	CHECK(script.detailScale == 12.0f);
	CHECK(script.detailStrength == 0.75f);
	const MaterialDescription material = toMaterial(script);
	CHECK(material.detail.strength == 0.75f);
	CHECK(material.detail.scale == 12.0f);
	CHECK(material.textures[static_cast<std::size_t>(TextureSlot::Detail)].isBound());
	CHECK(material.has(MaterialFeature::Detail));
	const std::string written = writeAll(basic);
	CHECK(written.find("\tdetail \"textures/stone_detail.tga\" 12 0.75\n") != std::string::npos);
	CHECK(written.find("textureSlot detail") == std::string::npos);
	const std::vector<SurfaceScript> again = parseAll(written);
	REQUIRE(again.size() == 1);
	CHECK(again.front().detailScale == 12.0f);
	CHECK(again.front().detailStrength == 0.75f);
	CHECK(writeAll(again) == written);

	// Strength defaults to 0.5 when omitted and is clamped into [0, 1].
	const auto defaults = parseAll("s\n{\n detail \"d.tga\" 4\n}\n");
	REQUIRE(defaults.size() == 1);
	CHECK(defaults.front().detailStrength == 0.5f);
	CHECK(writeAll(defaults).find("\tdetail \"d.tga\" 4\n") != std::string::npos);
	const auto high = parseAll("s\n{\n detail \"d.tga\" 4 3\n}\n");
	CHECK(high.front().detailStrength == 1.0f);
	const auto low = parseAll("s\n{\n detail \"d.tga\" 4 -2\n}\n");
	CHECK(low.front().detailStrength == 0.0f);

	// Bad arguments are diagnosed and leave the slot unbound.
	std::vector<ScriptDiagnostic> diagnostics;
	const auto badScale = parseAll("s\n{\n detail \"bad.tga\" 0\n}\n", &diagnostics);
	REQUIRE(badScale.size() == 1);
	CHECK_FALSE(badScale.front()
			.textures[static_cast<std::size_t>(TextureSlot::Detail)]
			.isBound());
	REQUIRE(diagnostics.size() == 1);
	CHECK(diagnostics[0].line == 3);
	CHECK(diagnostics[0].message.find("positive") != std::string::npos);
	const auto missing = parseAll("s\n{\n detail \"only.tga\"\n}\n", &diagnostics);
	REQUIRE(diagnostics.size() == 1);
	CHECK(diagnostics[0].message.find("needs 2") != std::string::npos);
	REQUIRE(missing.size() == 1);
	CHECK_FALSE(missing.front()
			.textures[static_cast<std::size_t>(TextureSlot::Detail)]
			.isBound());

	// Extra detail-slot metadata is kept in a textureSlot block next to the detail line.
	const std::vector<SurfaceScript> metadata = parseAll(R"lss(stone
{
    detail "detail.tga" 6 0.25
    textureSlot detail
    {
        texture "detail.tga"
        texCoord 1
        uvTransform 0.5 0.25 2 3 0
    }
}
)lss");
	REQUIRE(metadata.size() == 1);
	const TextureBinding& detailed =
		metadata.front().textures[static_cast<std::size_t>(TextureSlot::Detail)];
	CHECK(detailed.texCoord == 1u);
	CHECK(detailed.transform.enabled);
	CHECK(detailed.transform.scale == glm::fvec2(2.0f, 3.0f));
	CHECK(toMaterial(metadata.front())
			.textures[static_cast<std::size_t>(TextureSlot::Detail)]
			.texCoord == 1u);
	const std::string metadataText = writeAll(metadata);
	CHECK(metadataText.find("\tdetail \"detail.tga\" 6 0.25\n") != std::string::npos);
	CHECK(metadataText.find("\ttextureSlot detail\n") != std::string::npos);
	CHECK(writeAll(parseAll(metadataText)) == metadataText);
}

TEST_CASE("The forward pass packs and binds the detail layer", "[detail][forwardpass]")
{
	CHECK(sizeof(Lotte::Gfx::MaterialSurfaceUniforms) == 880u);
	MaterialDescription material;
	const Lotte::Gfx::MaterialSurfaceUniforms defaults =
		Lotte::Gfx::materialSurfaceUniforms(material);
	CHECK(defaults.detail == glm::fvec4(0.5f, 8.0f, 2.0f, 0.0f));
	CHECK(defaults.macro == glm::fvec4(0.0f, 1.0f, 0.0f, 0.0f));
	CHECK(defaults.uvRow0[19] == glm::fvec4(1.0f, 0.0f, 0.0f, 0.0f));
	CHECK(defaults.uvRow1[19] == glm::fvec4(0.0f, 1.0f, 0.0f, 0.0f));
	CHECK((defaults.features.x & static_cast<std::uint32_t>(MaterialFeature::Detail)) == 0u);

	material.detail.strength = 0.8f;
	material.detail.scale = 6.0f;
	TextureBinding& binding = material.textures[static_cast<std::size_t>(TextureSlot::Detail)];
	binding.texture = 7;
	binding.texCoord = 1;
	binding.transform.enabled = true;
	binding.transform.scale = glm::fvec2(2.0f, 3.0f);
	const Lotte::Gfx::MaterialSurfaceUniforms uniforms =
		Lotte::Gfx::materialSurfaceUniforms(material);
	CHECK(uniforms.detail == glm::fvec4(0.8f, 6.0f, 2.0f, 0.0f));
	CHECK(uniforms.uvRow0[19] == glm::fvec4(2.0f, 0.0f, 0.0f, 1.0f));
	CHECK(uniforms.uvRow1[19] == glm::fvec4(0.0f, 3.0f, 0.0f, 0.0f));
	CHECK((uniforms.features.x & static_cast<std::uint32_t>(MaterialFeature::Detail)) != 0u);
}

