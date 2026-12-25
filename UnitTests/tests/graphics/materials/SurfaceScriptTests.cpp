/**
 * @file SurfaceScriptTests.cpp
 * @brief Checks the Lotte surface script dialect: directives, stages, diagnostics and the
 *        round trip through the writer.
 *
 * The dialect has three properties worth pinning, and one of them is not about parsing at
 * all:
 *
 * - **It says what it was told.** Every directive lands on the enum or the field it names,
 *   and Quake's spellings mean the same thing as the canonical ones.
 * - **It recovers.** A bad line produces one diagnostic with the right line number and the
 *   rest of the file still parses - a hand-written material file must not disappear because
 *   of one typo.
 * - **It round-trips.** `parse(write(parse(text)))` is `parse(text)`, which is what lets the
 *   writer serve as a normaliser for a converted Quake file instead of being a debug dump.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Material/LteSurfaceScript.hpp>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace Lotte::Material;

/// @brief A surface exercising every surface-level directive the dialect defines.
constexpr const char* kSample = R"lss(
// an additive glow surface, written the way a Quake material would be
textures/sfx/cloudshadow
{
    surfaceParm noMarks
    surfaceParm castShadow
    cull none
    alphaTest greaterOrEqual 0.4
    blend additive
    depthWrite off
    queue transparent 3
    polygonOffset -1 -2
    fog off
    editorImage "textures/sfx/cloudshadow_ed.tga"
    sampler trilinear clamp border
    stage
    {
        texture "textures/sfx/cloudshadow.tga"
        sampler nearest repeat
        uvMod scroll 0.05 0.1
        uvMod stretch 0.2 wave triangle 0.5 0.5 0 2
        colourGen wave sine 0.6 0.4 0 1
        alphaGen constant 0.5
        depthWrite off
        blend blend
    }
    stage
    {
        texture "textures/sfx/cloudshadow2.tga"
    }
}
)lss";

/// @brief A surface written entirely with Quake's spellings.
constexpr const char* kLegacy = R"lss(
textures/sfx/legacy
{
    surfaceparm nodraw
    sort banner
    blendfunc add
    stage
    {
        map textures/sfx/legacy.tga
        tcMod scroll 0 0.5
        rgbGen identity
        deformVertexes wave 2 sin 0 1 0 3
    }
}
)lss";

} // namespace

TEST_CASE("A surface script parses every surface directive", "[material][script]")
{
	std::istringstream input(kSample);
	std::vector<SurfaceScript> scripts;
	std::vector<ScriptDiagnostic> diagnostics;
	REQUIRE(parseSurfaceScripts(input, scripts, &diagnostics));
	REQUIRE(diagnostics.empty());
	REQUIRE(scripts.size() == 1);

	const SurfaceScript& script = scripts.front();
	REQUIRE(script.name == "textures/sfx/cloudshadow");
	CHECK(hasSurfaceFlag(script.surfaceFlags, SurfaceFlag::NoMarks));
	CHECK(hasSurfaceFlag(script.surfaceFlags, SurfaceFlag::CastShadow));
	CHECK_FALSE(hasSurfaceFlag(script.surfaceFlags, SurfaceFlag::NoDraw));
	CHECK(script.state.cull == Kld::CullMode::NoCulling);
	CHECK(script.state.alphaTest.enabled);
	CHECK(script.state.alphaTest.compare == Kld::CompareOp::GreaterOrEqual);
	CHECK(script.state.alphaTest.reference == Catch::Approx(0.4f));
	CHECK(script.state.blend.enabled);
	CHECK(script.state.blend.srcColour == Kld::BlendFactor::One);
	CHECK(script.state.blend.dstColour == Kld::BlendFactor::One);
	CHECK_FALSE(script.state.depth.writeEnabled);
	CHECK(script.state.queue == RenderQueue::Transparent);
	CHECK(script.state.queueOffset == 3);
	CHECK(script.state.polygonOffset);
	CHECK(script.state.polygonOffsetFactor == Catch::Approx(-1.0f));
	CHECK(script.state.polygonOffsetUnits == Catch::Approx(-2.0f));
	CHECK_FALSE(script.state.fog);
	CHECK(script.editorImage == "textures/sfx/cloudshadow_ed.tga");
	REQUIRE(script.sampler.has_value());
	CHECK(script.sampler->filtering == Kld::SamplerFiltering::LINEAR_MIPMAP_LINEAR);
	CHECK(script.sampler->wrapS == Kld::SamplerWrapping::CLAMP_TO_EDGE);
	CHECK(script.sampler->wrapT == Kld::SamplerWrapping::CLAMP_TO_BORDER);
}

TEST_CASE("A surface script parses stages in order", "[material][script]")
{
	std::istringstream input(kSample);
	std::vector<SurfaceScript> scripts;
	REQUIRE(parseSurfaceScripts(input, scripts));
	REQUIRE(scripts.size() == 1);

	const SurfaceScript& script = scripts.front();
	REQUIRE(script.stages.size() == 2);
	REQUIRE(script.texturePaths.size() == 2);
	CHECK(script.texturePaths[0] == "textures/sfx/cloudshadow.tga");

	const MaterialStage& first = script.stages[0];
	CHECK(first.texture.texture == 0);
	REQUIRE(first.texture.sampler.has_value());
	CHECK(first.texture.sampler->filtering == Kld::SamplerFiltering::NEAREST);
	CHECK(first.texture.sampler->wrapS == Kld::SamplerWrapping::REPEAT);
	CHECK(first.texture.sampler->wrapT == Kld::SamplerWrapping::REPEAT);
	REQUIRE(first.uvModifiers.size() == 2);
	CHECK(first.uvModifiers[0].kind == UvModifierKind::Scroll);
	CHECK(first.uvModifiers[0].scroll.x == Catch::Approx(0.05f));
	CHECK(first.uvModifiers[0].scroll.y == Catch::Approx(0.1f));
	CHECK(first.uvModifiers[1].kind == UvModifierKind::Stretch);
	CHECK(first.uvModifiers[1].wave.kind == Euph::Util::Noise::Waveform::Triangle);
	CHECK(first.uvModifiers[1].wave.frequency == Catch::Approx(2.0f));
	CHECK(first.colour.source == ColourSource::Wave);
	CHECK(first.colour.wave.base == Catch::Approx(0.6f));
	CHECK(first.alpha.source == AlphaSource::Constant);
	CHECK(first.alpha.constant == Catch::Approx(0.5f));
	REQUIRE(first.depthWrite.has_value());
	CHECK_FALSE(*first.depthWrite);
	REQUIRE(first.blend.has_value());
	CHECK(first.blend->enabled);

	CHECK(script.stages[1].texture.texture == 1);
	CHECK(script.texturePaths[1] == "textures/sfx/cloudshadow2.tga");
}

TEST_CASE("Quake spellings are aliases of the canonical keywords", "[material][script]")
{
	SECTION("aliases are accepted by default")
	{
		std::istringstream input(kLegacy);
		std::vector<SurfaceScript> scripts;
		std::vector<ScriptDiagnostic> diagnostics;
		REQUIRE(parseSurfaceScripts(input, scripts, &diagnostics));
		REQUIRE(scripts.size() == 1);
		const SurfaceScript& script = scripts.front();
		CHECK(hasSurfaceFlag(script.surfaceFlags, SurfaceFlag::NoDraw));
		CHECK(script.state.queue == RenderQueue::Overlay);
		CHECK(script.state.blend.enabled);
		CHECK(script.state.blend.srcColour == Kld::BlendFactor::One);
		REQUIRE(script.stages.size() == 1);
		REQUIRE(script.stages.front().uvModifiers.size() == 1);
		CHECK(script.stages.front().uvModifiers.front().kind == UvModifierKind::Scroll);
		REQUIRE(script.stages.front().deforms.size() == 1);
		CHECK(script.stages.front().deforms.front().kind == DeformKind::Wave);
		CHECK(script.stages.front().deforms.front().spread == Catch::Approx(2.0f));
	}

	SECTION("aliases can be switched off")
	{
		ScriptParseOptions options;
		options.allowLegacyKeywords = false;
		std::istringstream input(kLegacy);
		std::vector<SurfaceScript> scripts;
		std::vector<ScriptDiagnostic> diagnostics;
		CHECK_FALSE(parseSurfaceScripts(input, scripts, &diagnostics, options));
		REQUIRE(scripts.size() == 1);
		// `surfaceparm` is not an alias, it is a spelling: keyword matching folds case, so
		// only the genuinely different words (`sort`, `map`, `tcMod`, `rgbGen`, ...) are
		// rejected.
		CHECK(scripts.front().surfaceFlags == surfaceFlag(SurfaceFlag::NoDraw));
		REQUIRE_FALSE(diagnostics.empty());
		bool mentionedSort = false;
		for (const ScriptDiagnostic& diagnostic : diagnostics) {
			if (diagnostic.message.find("sort") != std::string::npos)
				mentionedSort = true;
		}
		CHECK(mentionedSort);
		// The stage block itself is structural, not a keyword alias, so it still opened.
		REQUIRE(scripts.front().stages.size() == 1);
		CHECK(scripts.front().stages.front().texture.texture == NoIndex);
	}
}

TEST_CASE("A malformed line is reported with its line number", "[material][script]")
{
	const std::string text = "textures/broken\n{\n    surfaceParm noSuchFlag\n    cull sideways\n"
							"}\n";
	std::istringstream input(text);
	std::vector<SurfaceScript> scripts;
	std::vector<ScriptDiagnostic> diagnostics;
	CHECK_FALSE(parseSurfaceScripts(input, scripts, &diagnostics));
	REQUIRE(scripts.size() == 1);
	REQUIRE(diagnostics.size() == 2);
	CHECK(diagnostics[0].line == 3);
	CHECK(diagnostics[0].message.find("noSuchFlag") != std::string::npos);
	CHECK(diagnostics[1].line == 4);
	CHECK(diagnostics[1].message.find("sideways") != std::string::npos);
}

TEST_CASE("An unclosed block is reported once", "[material][script]")
{
	std::istringstream input("textures/half\n{\n    stage\n    {\n");
	std::vector<SurfaceScript> scripts;
	std::vector<ScriptDiagnostic> diagnostics;
	CHECK_FALSE(parseSurfaceScripts(input, scripts, &diagnostics));
	REQUIRE(scripts.size() == 1);
	REQUIRE(scripts.front().stages.size() == 1);
	CHECK_FALSE(diagnostics.empty());
	CHECK(diagnostics.back().message.find("unclosed") != std::string::npos);
}

TEST_CASE("The writer round-trips the parser's output", "[material][script]")
{
	std::istringstream firstPass(kSample);
	std::vector<SurfaceScript> parsed;
	REQUIRE(parseSurfaceScripts(firstPass, parsed));
	REQUIRE(parsed.size() == 1);

	std::ostringstream written;
	writeSurfaceScripts(written, parsed);

	std::istringstream secondPass(written.str());
	std::vector<SurfaceScript> reparsed;
	std::vector<ScriptDiagnostic> diagnostics;
	REQUIRE(parseSurfaceScripts(secondPass, reparsed, &diagnostics));
	REQUIRE(diagnostics.empty());
	REQUIRE(reparsed.size() == parsed.size());

	const SurfaceScript& before = parsed.front();
	const SurfaceScript& after = reparsed.front();
	CHECK(after.name == before.name);
	CHECK(after.surfaceFlags == before.surfaceFlags);
	CHECK(after.editorImage == before.editorImage);
	CHECK(after.sampler == before.sampler);
	CHECK(after.state == before.state);
	CHECK(after.texturePaths == before.texturePaths);
	REQUIRE(after.stages.size() == before.stages.size());
	for (std::size_t index = 0; index < before.stages.size(); ++index) {
		CHECK(after.stages[index].texture.texture == before.stages[index].texture.texture);
		CHECK(after.stages[index].texture.sampler == before.stages[index].texture.sampler);
		CHECK(after.stages[index].uvModifiers.size() == before.stages[index].uvModifiers.size());
		CHECK(after.stages[index].deforms.size() == before.stages[index].deforms.size());
		CHECK(after.stages[index].colour.source == before.stages[index].colour.source);
		CHECK(after.stages[index].alpha.source == before.stages[index].alpha.source);
	}
}

TEST_CASE("A script becomes a material without a second material system", "[material][script]")
{
	const std::string text = "textures/glass\n{\n    surfaceParm trans\n    surfaceParm noLighting\n"
							"    cull none\n    blend alpha\n    sampler linear repeat\n    stage\n    {\n"
							"        texture \"textures/glass.tga\"\n    }\n}\n";
	std::istringstream input(text);
	std::vector<SurfaceScript> scripts;
	REQUIRE(parseSurfaceScripts(input, scripts));
	REQUIRE(scripts.size() == 1);

	const MaterialDescription material = toMaterial(scripts.front(), 4);
	CHECK(material.name == "textures/glass");
	CHECK(material.script == 4);
	CHECK(material.unlit);
	REQUIRE(material.samplerOverride.has_value());
	CHECK(material.samplerOverride->filtering == Kld::SamplerFiltering::LINEAR);
	CHECK(material.samplerOverride->wrapS == Kld::SamplerWrapping::REPEAT);
	CHECK(material.alphaMode == AlphaMode::Blend);
	CHECK(material.doubleSided);
	CHECK(material.metallicFactor == Catch::Approx(0.0f));
	CHECK(material.roughnessFactor == Catch::Approx(1.0f));
	REQUIRE(material.hasStages());
	REQUIRE(material.stages.size() == 1);
	CHECK(textureAt(material, TextureSlot::BaseColour).texture == 0);
	CHECK(material.state.blend.enabled);
}

TEST_CASE("Texture paths resolve through a caller-supplied table", "[material][script]")
{
	std::istringstream input("textures/animated\n{\n    stage\n    {\n"
							 "        textureAnimation \"a.tga\" \"b.tga\" 8\n    }\n}\n");
	std::vector<SurfaceScript> scripts;
	REQUIRE(parseSurfaceScripts(input, scripts));
	REQUIRE(scripts.size() == 1);
	REQUIRE(scripts.front().texturePaths.size() == 2);

	const SurfaceScript resolved = resolveTexturePaths(
		scripts.front(), [](std::string_view path) -> std::uint32_t {
			if (path == "a.tga")
				return 7;
			if (path == "b.tga")
				return 9;
			return NoIndex;
		});
	REQUIRE(resolved.stages.size() == 1);
	REQUIRE(resolved.stages.front().animationFrames.size() == 2);
	CHECK(resolved.stages.front().animationFrames[0] == 7);
	CHECK(resolved.stages.front().animationFrames[1] == 9);
	CHECK(resolved.stages.front().animationFps == Catch::Approx(8.0f));
}

TEST_CASE("A sampler resolves per binding, then per material, then by default", "[material]")
{
	MaterialDescription material;
	// 1. Nothing set anywhere: the model's default sampler applies.
	CHECK(&samplerFor(material, TextureSlot::BaseColour) == &defaultSampler);

	// 2. A material-wide override is the opt-in for a multi-texture surface.
	SamplerDescription override;
	override.filtering = Kld::SamplerFiltering::NEAREST;
	override.wrapS = Kld::SamplerWrapping::CLAMP_TO_EDGE;
	material.samplerOverride = override;
	CHECK(samplerFor(material, TextureSlot::Normal).filtering == Kld::SamplerFiltering::NEAREST);

	// 3. A binding's own sampler wins over the override, which is glTF's model.
	SamplerDescription own;
	own.filtering = Kld::SamplerFiltering::LINEAR;
	own.wrapS = Kld::SamplerWrapping::MIRRORED_REPEAT;
	material.textures[static_cast<std::size_t>(TextureSlot::Normal)].sampler = own;
	CHECK(samplerFor(material, TextureSlot::Normal).filtering
		  == Kld::SamplerFiltering::LINEAR);
	CHECK(samplerFor(material, TextureSlot::Normal).wrapS
		  == Kld::SamplerWrapping::MIRRORED_REPEAT);
	// ... and the other slots still take the override.
	CHECK(samplerFor(material, TextureSlot::BaseColour).filtering
		  == Kld::SamplerFiltering::NEAREST);
}

TEST_CASE("Every enum name table round-trips", "[material][model]")
{
	using namespace Lotte::Material;
	for (const SurfaceFlag flag : allSurfaceFlags()) {
		SurfaceFlag parsed = SurfaceFlag::NoDraw;
		REQUIRE(parseSurfaceFlag(surfaceFlagName(flag), parsed));
		CHECK(parsed == flag);
	}
	for (const AlphaMode mode : { AlphaMode::Opaque, AlphaMode::Mask, AlphaMode::Blend }) {
		AlphaMode parsed = AlphaMode::Opaque;
		REQUIRE(parseAlphaMode(alphaModeName(mode), parsed));
		CHECK(parsed == mode);
	}
	for (const BlendPreset preset : { BlendPreset::Opaque, BlendPreset::Alpha,
									  BlendPreset::PremultipliedAlpha, BlendPreset::Additive,
									  BlendPreset::Multiply, BlendPreset::Filter,
									  BlendPreset::InverseDestinationAlpha }) {
		BlendPreset parsed = BlendPreset::Opaque;
		REQUIRE(parseBlendPreset(blendPresetName(preset), parsed));
		CHECK(parsed == preset);
	}
	// `always` and `alwaysPass` are the same comparison; either spelling must parse.
	Kld::CompareOp compare = Kld::CompareOp::Never;
	REQUIRE(parseCompareOp("always", compare));
	CHECK(compare == Kld::CompareOp::AlwaysPass);
	REQUIRE(parseCompareOp("alwaysPass", compare));
	CHECK(compare == Kld::CompareOp::AlwaysPass);
	for (const ShadingModel model : { ShadingModel::Flat, ShadingModel::Gouraud,
										  ShadingModel::Phong, ShadingModel::Blinn, ShadingModel::Toon,
										  ShadingModel::OrenNayar, ShadingModel::Minnaert,
										  ShadingModel::CookTorrance, ShadingModel::Unlit,
										  ShadingModel::Fresnel, ShadingModel::Pbr }) {
		ShadingModel parsedModel = ShadingModel::Pbr;
		REQUIRE(parseShadingModel(shadingModelName(model), parsedModel));
		CHECK(parsedModel == model);
	}
	for (const TextureOp op : { TextureOp::Multiply, TextureOp::Add, TextureOp::Subtract,
								TextureOp::Divide, TextureOp::SmoothAdd, TextureOp::SignedAdd }) {
		TextureOp parsedOp = TextureOp::Multiply;
		REQUIRE(parseTextureOp(textureOpName(op), parsedOp));
		CHECK(parsedOp == op);
	}
	for (const RefractionMode mode : { RefractionMode::ScreenSpace, RefractionMode::Cubemap }) {
		RefractionMode parsedMode = RefractionMode::ScreenSpace;
		REQUIRE(parseRefractionMode(refractionModeName(mode), parsedMode));
		CHECK(parsedMode == mode);
	}
	for (const RefractionType type : { RefractionType::Solid, RefractionType::Thin }) {
		RefractionType parsedType = RefractionType::Solid;
		REQUIRE(parseRefractionType(refractionTypeName(type), parsedType));
		CHECK(parsedType == type);
	}
	for (const TextureMapping mapping : { TextureMapping::Uv, TextureMapping::Sphere,
									   TextureMapping::Cylinder, TextureMapping::Box,
									   TextureMapping::Plane, TextureMapping::Other }) {
		TextureMapping parsedMapping = TextureMapping::Uv;
		REQUIRE(parseTextureMapping(textureMappingName(mapping), parsedMapping));
		CHECK(parsedMapping == mapping);
	}
	for (const TextureFlag flag : { TextureFlag::Invert, TextureFlag::UseAlpha,
								   TextureFlag::IgnoreAlpha }) {
		TextureFlag parsedFlag = TextureFlag::Invert;
		REQUIRE(parseTextureFlag(textureFlagName(flag), parsedFlag));
		CHECK(parsedFlag == flag);
	}
}



TEST_CASE("Core properties and named extension texture slots round-trip through .lss",
		  "[material][script]")
{
	const std::string text = R"lss(
textures/pbr
{
    baseColour 0.5 0.6 0.7 0.8
    metallic 0.9
    roughness 0.2
    emissive 1 0.5 0.25
    emissiveStrength 2
    normalScale 1.5
    occlusionStrength 0.5
    clearcoat 0.8 0.1 0.7
    sheen 0.2 0.1 0.05 0.3
    transmission 0.4
    volume 2 5 0.9 0.8 0.7
    ior 1.33
    iridescence 0.5 1.4 100 300
    anisotropy 0.6 0.25
    dispersion 0.1
    refractionMode cubemap
    refractionType thin
    detailNormal "dn.png" 0.75 udn
    specular 0.8 0.9 0.8 0.7
    parallax 0.05 steps 24 selfShadow 0.5 curvature 0.25 -0.5 silhouette curved
    textureSlot clearcoat
    {
        texture "cc.png"
        sampler nearest clamp
        texCoord 1
        uvTransform 0.1 0.2 2 3 0.5
        factor 0.5
    }
    textureSlot clearcoatNormal
    {
        texture "ccn.png"
        factor 0.8
    }
    textureSlot iridescenceThickness
    {
        texture "ith.png"
    }
}
)lss";
	std::istringstream input(text);
	std::vector<SurfaceScript> scripts;
	std::vector<ScriptDiagnostic> diagnostics;
	REQUIRE(parseSurfaceScripts(input, scripts, &diagnostics));
	REQUIRE(diagnostics.empty());
	REQUIRE(scripts.size() == 1);
	const SurfaceScript& script = scripts.front();
	CHECK(script.baseColourFactor == glm::vec4(0.5f, 0.6f, 0.7f, 0.8f));
	CHECK(script.metallicFactor == Catch::Approx(0.9f));
	CHECK(script.roughnessFactor == Catch::Approx(0.2f));
	CHECK(script.emissiveFactor == glm::vec3(1.0f, 0.5f, 0.25f));
	CHECK(script.emissiveStrength == Catch::Approx(2.0f));
	CHECK(script.normalScale == Catch::Approx(1.5f));
	CHECK(script.occlusionStrength == Catch::Approx(0.5f));
	CHECK(script.clearcoatNormalScale == Catch::Approx(0.7f));
	CHECK(script.ior == Catch::Approx(1.33f));
	CHECK(script.dispersion == Catch::Approx(0.1f));
	CHECK(script.refractionMode == RefractionMode::Cubemap);
	CHECK(script.refractionType == RefractionType::Thin);
	CHECK(script.detailNormalStrength == Catch::Approx(0.75f));
	CHECK(script.detailNormalBlend == DetailNormalBlend::Udn);
	CHECK(script.textures[static_cast<std::size_t>(TextureSlot::DetailNormal)].isBound());
	CHECK(script.heightScale == Catch::Approx(0.05f));
	CHECK(script.parallaxSteps == 24u);
	CHECK(script.parallaxSelfShadow == Catch::Approx(0.5f));
	CHECK(script.parallaxCurvature == glm::vec2(0.25f, -0.5f));
	CHECK(script.parallaxSilhouetteClip);
	CHECK(script.parallaxCurvedHorizon);

	const auto clearcoatSlot = static_cast<std::size_t>(TextureSlot::Clearcoat);
	const TextureBinding& clearcoat = script.textures[clearcoatSlot];
	CHECK(clearcoat.isBound());
	CHECK(script.texturePaths[clearcoat.texture] == "cc.png");
	REQUIRE(clearcoat.sampler.has_value());
	CHECK(clearcoat.sampler->filtering == Kld::SamplerFiltering::NEAREST);
	CHECK(clearcoat.sampler->wrapS == Kld::SamplerWrapping::CLAMP_TO_EDGE);
	CHECK(clearcoat.texCoord == 1);
	CHECK(clearcoat.transform.enabled);
	CHECK(clearcoat.transform.offset.x == Catch::Approx(0.1f));
	CHECK(clearcoat.transform.scale.y == Catch::Approx(3.0f));
	CHECK(clearcoat.factor == Catch::Approx(0.5f));
	const auto normalSlot = static_cast<std::size_t>(TextureSlot::ClearcoatNormal);
	CHECK(script.textures[normalSlot].factor == Catch::Approx(0.8f));
	const auto thicknessSlot = static_cast<std::size_t>(TextureSlot::IridescenceThickness);
	CHECK(script.textures[thicknessSlot].isBound());

	// Writer round-trips the same authored values.
	std::ostringstream written;
	writeSurfaceScripts(written, std::span<const SurfaceScript>(&script, 1));
	std::istringstream reparsed(written.str());
	std::vector<SurfaceScript> again;
	REQUIRE(parseSurfaceScripts(reparsed, again));
	REQUIRE(again.size() == 1);
	CHECK(again.front().baseColourFactor == script.baseColourFactor);
	CHECK(again.front().metallicFactor == Catch::Approx(script.metallicFactor));
	CHECK(again.front().clearcoatNormalScale == Catch::Approx(script.clearcoatNormalScale));
	CHECK(again.front().parallaxSteps == script.parallaxSteps);
	CHECK(again.front().parallaxSelfShadow == Catch::Approx(script.parallaxSelfShadow));
	CHECK(again.front().parallaxCurvature == script.parallaxCurvature);
	CHECK(again.front().parallaxSilhouetteClip);
	CHECK(again.front().parallaxCurvedHorizon);
	CHECK(again.front().refractionMode == RefractionMode::Cubemap);
	CHECK(again.front().refractionType == RefractionType::Thin);
	CHECK(again.front().detailNormalStrength == Catch::Approx(0.75f));
	CHECK(again.front().detailNormalBlend == DetailNormalBlend::Udn);
	CHECK(again.front().textures[clearcoatSlot].texture == script.textures[clearcoatSlot].texture);
	CHECK(again.front().textures[clearcoatSlot].factor == Catch::Approx(clearcoat.factor));
	CHECK(again.front().textures[clearcoatSlot].transform.enabled);
	CHECK(again.front().textures[normalSlot].factor == Catch::Approx(0.8f));

	const MaterialDescription material = toMaterial(script, NoIndex);
	CHECK(material.metallicFactor == Catch::Approx(0.9f));
	CHECK(material.roughnessFactor == Catch::Approx(0.2f));
	CHECK(material.clearcoatNormalScale == Catch::Approx(0.7f));
	CHECK(material.refractionMode == RefractionMode::Cubemap);
	CHECK(material.refractionType == RefractionType::Thin);
	CHECK(material.detail.normalStrength == Catch::Approx(0.75f));
	CHECK(material.detail.normalBlend == DetailNormalBlend::Udn);
	CHECK(textureAt(material, TextureSlot::Clearcoat).factor == Catch::Approx(0.5f));
	CHECK(textureAt(material, TextureSlot::Clearcoat).sampler.has_value());

	const SurfaceScript resolved = resolveTexturePaths(
		script, [](std::string_view path) -> std::uint32_t {
			return path == "cc.png" ? 42u : NoIndex;
		});
	CHECK(resolved.textures[clearcoatSlot].texture == 42u);
	CHECK(resolved.textures[normalSlot].texture == NoIndex);
}


TEST_CASE("Legacy Phong fields and texture-stack metadata round-trip through .lss",
		  "[material][script]")
{
	const std::string text = R"lss(
textures/legacy_assimp
{
    ambient 0.1 0.2 0.3
    specularColour 0.9 0.8 0.7
    transparent 0.7 0.6 0.5
    reflective 0.3 0.2 0.1
    reflectivity 0.25
    shininess 64
    shininessStrength 0.5
    shadingModel phong
    wireframe on
    opacity 0.35
    ior 1.33
    cull none
    blend additive
    textureSlot baseColour
    {
        texture "diffuse.png"
        factor 0.8
        textureOp add
        textureMapping sphere
        mappingAxis 0 0 1
        texFlags invert useAlpha
        sampler nearest clamp mirror
        texCoord 1
    }
    textureLayer baseColour 1
    {
        texture "detail.png"
        textureOp subtract
        factor 0.5
    }
    textureSlot opacity
    {
        texture "opacity.png"
    }
}
)lss";
	std::istringstream input(text);
	std::vector<SurfaceScript> scripts;
	std::vector<ScriptDiagnostic> diagnostics;
	REQUIRE(parseSurfaceScripts(input, scripts, &diagnostics));
	REQUIRE(diagnostics.empty());
	REQUIRE(scripts.size() == 1);
	const SurfaceScript& script = scripts.front();
	CHECK(script.ambientColour == glm::vec3(0.1f, 0.2f, 0.3f));
	CHECK(script.specularColour == glm::vec3(0.9f, 0.8f, 0.7f));
	CHECK(script.transparentColour == glm::vec3(0.7f, 0.6f, 0.5f));
	CHECK(script.reflectiveColour == glm::vec3(0.3f, 0.2f, 0.1f));
	CHECK(script.reflectivity == Catch::Approx(0.25f));
	CHECK(script.shininess == Catch::Approx(64.0f));
	CHECK(script.shininessStrength == Catch::Approx(0.5f));
	CHECK(script.shadingModel == ShadingModel::Phong);
	CHECK(script.state.wireframe);
	CHECK(script.baseColourFactor.a == Catch::Approx(0.35f));
	CHECK(script.state.cull == Kld::CullMode::NoCulling);
	CHECK(script.state.blend.enabled);
	CHECK(script.state.blend.srcColour == Kld::BlendFactor::One);

	const auto baseIndex = static_cast<std::size_t>(TextureSlot::BaseColour);
	const TextureBinding& base = script.textures[baseIndex];
	CHECK(script.texturePaths[base.texture] == "diffuse.png");
	CHECK(base.factor == Catch::Approx(0.8f));
	CHECK(base.op == TextureOp::Add);
	CHECK(base.mapping == TextureMapping::Sphere);
	CHECK(base.mappingAxis == glm::vec3(0.0f, 0.0f, 1.0f));
	CHECK(base.flags == (textureFlag(TextureFlag::Invert) | textureFlag(TextureFlag::UseAlpha)));
	CHECK(base.texCoord == 1);
	REQUIRE(base.sampler.has_value());
	CHECK(base.sampler->filtering == Kld::SamplerFiltering::NEAREST);
	CHECK(base.sampler->wrapS == Kld::SamplerWrapping::CLAMP_TO_EDGE);
	CHECK(base.sampler->wrapT == Kld::SamplerWrapping::MIRRORED_REPEAT);
	REQUIRE(script.textureLayers.size() == 1);
	CHECK(script.textureLayers.front().slot == TextureSlot::BaseColour);
	CHECK(script.textureLayers.front().binding.stack == 1);
	CHECK(script.textureLayers.front().binding.op == TextureOp::Subtract);
	CHECK(script.texturePaths[script.textureLayers.front().binding.texture] == "detail.png");
	const auto opacityIndex = static_cast<std::size_t>(TextureSlot::Opacity);
	CHECK(script.textures[opacityIndex].isBound());

	std::ostringstream written;
	writeSurfaceScripts(written, std::span<const SurfaceScript>(&script, 1));
	std::istringstream reparsedInput(written.str());
	std::vector<SurfaceScript> again;
	REQUIRE(parseSurfaceScripts(reparsedInput, again));
	REQUIRE(again.size() == 1);
	const SurfaceScript& after = again.front();
	CHECK(after.ambientColour == script.ambientColour);
	CHECK(after.specularColour == script.specularColour);
	CHECK(after.transparentColour == script.transparentColour);
	CHECK(after.reflectiveColour == script.reflectiveColour);
	CHECK(after.reflectivity == Catch::Approx(script.reflectivity));
	CHECK(after.shininess == Catch::Approx(script.shininess));
	CHECK(after.shininessStrength == Catch::Approx(script.shininessStrength));
	CHECK(after.shadingModel == script.shadingModel);
	CHECK(after.state == script.state);
	CHECK(after.baseColourFactor == script.baseColourFactor);
	CHECK(after.textures[baseIndex].op == TextureOp::Add);
	CHECK(after.textures[baseIndex].mapping == TextureMapping::Sphere);
	CHECK(after.textures[baseIndex].mappingAxis == script.textures[baseIndex].mappingAxis);
	CHECK(after.textures[baseIndex].flags == script.textures[baseIndex].flags);
	REQUIRE(after.textureLayers.size() == 1);
	CHECK(after.textureLayers.front().slot == TextureSlot::BaseColour);
	CHECK(after.textureLayers.front().binding.stack == 1);
	CHECK(after.textureLayers.front().binding.op == TextureOp::Subtract);
	CHECK(after.textures[opacityIndex].isBound());

	const MaterialDescription material = toMaterial(script, NoIndex);
	CHECK(material.ambientColour == script.ambientColour);
	CHECK(material.specularColour == script.specularColour);
	CHECK(material.shininess == Catch::Approx(64.0f));
	CHECK(material.shadingModel == ShadingModel::Phong);
	CHECK(material.state.wireframe);
	REQUIRE(material.textureLayers.size() == 1);
	CHECK(material.textureLayers.front().binding.stack == 1);
}


TEST_CASE("A complete SurfaceScript survives the .lss round trip", "[material][script]")
{
	SurfaceScript original;
	original.name = "textures/roundtrip";
	original.surfaceFlags = surfaceFlag(SurfaceFlag::NoMarks) | surfaceFlag(SurfaceFlag::CastShadow);
	original.editorImage = "editor image.tga";

	SamplerDescription sampler;
	sampler.filtering = Kld::SamplerFiltering::LINEAR_MIPMAP_NEAREST;
	sampler.wrapS = Kld::SamplerWrapping::CLAMP_TO_EDGE;
	sampler.wrapT = Kld::SamplerWrapping::CLAMP_TO_BORDER;
	sampler.wrapR = Kld::SamplerWrapping::MIRRORED_REPEAT;
	sampler.maxAnisotropy = 8.0f;
	sampler.lodBias = -0.5f;
	original.sampler = sampler;

	original.state.cull = Kld::CullMode::Front;
	original.state.depth.testEnabled = false;
	original.state.depth.compare = Kld::CompareOp::Equal;
	original.state.depth.writeEnabled = false;
	original.state.alphaTest.enabled = false;
	original.state.alphaTest.compare = Kld::CompareOp::Equal;
	original.state.alphaTest.reference = 0.25f;
	original.state.blend = blendStateFor(BlendPreset::Additive);
	original.state.colourWriteMask = 0x05;
	original.state.polygonOffset = true;
	original.state.polygonOffsetFactor = -1.5f;
	original.state.polygonOffsetUnits = -2.5f;
	original.state.queue = RenderQueue::Overlay;
	original.state.queueOffset = 3;
	original.state.fog = false;
	original.state.wireframe = true;

	original.baseColourFactor = glm::vec4(0.1f, 0.2f, 0.3f, 0.4f);
	original.metallicFactor = 0.7f;
	original.roughnessFactor = 0.3f;
	original.emissiveFactor = glm::vec3(0.4f, 0.5f, 0.6f);
	original.emissiveStrength = 2.5f;
	original.normalScale = 1.2f;
	original.occlusionStrength = 0.6f;
	original.ambientColour = glm::vec3(0.1f, 0.2f, 0.3f);
	original.specularColour = glm::vec3(0.9f, 0.8f, 0.7f);
	original.transparentColour = glm::vec3(0.7f, 0.6f, 0.5f);
	original.reflectiveColour = glm::vec3(0.3f, 0.2f, 0.1f);
	original.reflectivity = 0.4f;
	original.shininess = 42.0f;
	original.shininessStrength = 0.8f;
	original.shadingModel = ShadingModel::Blinn;
	original.clearcoatFactor = 0.0f;
	original.clearcoatRoughness = 0.6f;
	original.clearcoatNormalScale = 0.7f;
	original.sheenColourFactor = glm::vec3(0.0f);
	original.sheenRoughness = 0.5f;
	original.transmissionFactor = 0.3f;
	original.thicknessFactor = 0.0f;
	original.attenuationDistance = std::numeric_limits<float>::infinity();
	original.attenuationColour = glm::vec3(0.9f, 0.8f, 0.7f);
	original.ior = 1.33f;
	original.iridescenceFactor = 0.0f;
	original.iridescenceIor = 1.4f;
	original.iridescenceThicknessMinimum = 50.0f;
	original.iridescenceThicknessMaximum = 250.0f;
	original.anisotropyStrength = 0.0f;
	original.anisotropyRotation = 0.3f;
	original.dispersion = 0.2f;
	original.specularFactor = 0.8f;
	original.specularColourFactor = glm::vec3(0.9f, 0.8f, 0.7f);
	original.scatterStrength = 0.0f;
	original.multiscatterColourFactor = glm::vec3(0.5f, 0.6f, 0.7f);
	original.scatterAnisotropy = 0.2f;
	original.heightScale = -0.05f;
	original.detailStrength = 0.25f;
	original.detailScale = 4.0f;
	original.detailNormalStrength = 0.75f;
	original.detailNormalBlend = DetailNormalBlend::Udn;

	for (std::size_t index = 0; index < TextureSlotCount; ++index) {
		const auto slot = static_cast<TextureSlot>(index);
		TextureBinding& binding = original.textures[index];
		binding.texture = original.addTexturePath(
			std::string("slot_") + std::string(textureSlotName(slot)) + ".png");
		binding.texCoord = static_cast<std::uint32_t>(index % 3);
		binding.factor = 0.5f + 0.01f * static_cast<float>(index);
		binding.stack = static_cast<std::uint32_t>(index % 2);
		binding.op = static_cast<TextureOp>(index % 6);
		binding.mapping = static_cast<TextureMapping>(index % 6);
		binding.mappingAxis = glm::vec3(0.1f * static_cast<float>(index), 1.0f, 0.2f);
		binding.flags = (index % 2 == 0 ? textureFlag(TextureFlag::Invert) : 0)
			| (index % 3 == 0 ? textureFlag(TextureFlag::UseAlpha) : 0);
		if (index % 2 == 0)
			binding.sampler = sampler;
	}
	TextureLayer layer;
	layer.slot = TextureSlot::BaseColour;
	layer.binding.texture = original.addTexturePath("detail.png");
	layer.binding.stack = 2;
	layer.binding.op = TextureOp::Subtract;
	layer.binding.factor = 0.25f;
	layer.binding.flags = textureFlag(TextureFlag::IgnoreAlpha);
	original.textureLayers.push_back(layer);

	MaterialStage stage;
	stage.texture.texture = original.addTexturePath("stage.png");
	stage.texture.sampler = sampler;
	stage.texture.texCoord = 2;
	stage.texture.factor = 0.75f;
	stage.texture.stack = 1;
	stage.texture.op = TextureOp::Divide;
	stage.texture.mapping = TextureMapping::Cylinder;
	stage.texture.mappingAxis = glm::vec3(0.0f, 0.0f, 1.0f);
	stage.texture.flags = textureFlag(TextureFlag::UseAlpha);
	stage.texture.transform.enabled = true;
	stage.texture.transform.offset = glm::vec2(0.25f, 0.5f);
	stage.texture.transform.scale = glm::vec2(2.0f, 3.0f);
	stage.texture.transform.rotation = 0.4f;
	stage.animationFrames = { original.addTexturePath("anim_a.png"),
							  original.addTexturePath("anim_b.png") };
	stage.animationFps = 12.5f;
	stage.uvSource = UvSource::Environment;
	UvModifier scroll;
	scroll.kind = UvModifierKind::Scroll;
	scroll.scroll = glm::vec2(0.05f, 0.1f);
	stage.uvModifiers.push_back(scroll);
	UvModifier stretch;
	stretch.kind = UvModifierKind::Stretch;
	stretch.stretch = 0.2f;
	stretch.wave.kind = Euph::Util::Noise::Waveform::Triangle;
	stretch.wave.frequency = 2.0f;
	stage.uvModifiers.push_back(stretch);
	stage.colour.source = ColourSource::Exact;
	stage.colour.exact = glm::vec3(0.2f, 0.3f, 0.4f);
	stage.alpha.source = AlphaSource::Constant;
	stage.alpha.constant = 0.5f;
	Deform bulge;
	bulge.kind = DeformKind::Bulge;
	bulge.spread = 2.0f;
	stage.deforms.push_back(bulge);
	Deform move;
	move.kind = DeformKind::Move;
	move.move = glm::vec3(1.0f, 2.0f, 3.0f);
	move.wave.amplitude = 0.5f;
	stage.deforms.push_back(move);
	stage.blend = blendStateFor(BlendPreset::Multiply);
	stage.depthWrite = false;
	original.stages.push_back(stage);



	std::ostringstream firstText;
	writeSurfaceScripts(firstText, std::span<const SurfaceScript>(&original, 1));
	std::istringstream firstInput(firstText.str());
	std::vector<SurfaceScript> firstParsed;
	std::vector<ScriptDiagnostic> diagnostics;
	REQUIRE(parseSurfaceScripts(firstInput, firstParsed, &diagnostics));
	REQUIRE(diagnostics.empty());
	REQUIRE(firstParsed.size() == 1);
	const SurfaceScript& first = firstParsed.front();

	const auto sameBinding = [](const TextureBinding& left, const TextureBinding& right,
								const std::vector<std::string>& leftPaths,
								const std::vector<std::string>& rightPaths) {
		const auto path = [](const std::vector<std::string>& paths, std::uint32_t index) {
			return index < paths.size() ? paths[index] : std::string {};
		};
		return path(leftPaths, left.texture) == path(rightPaths, right.texture)
			&& left.texCoord == right.texCoord && left.factor == right.factor
			&& left.stack == right.stack && left.op == right.op
			&& left.mapping == right.mapping && left.mappingAxis == right.mappingAxis
			&& left.flags == right.flags && left.transform == right.transform
			&& left.sampler == right.sampler;
	};

	CHECK(first.name == original.name);
	CHECK(first.surfaceFlags == original.surfaceFlags);
	CHECK(first.editorImage == original.editorImage);
	CHECK(first.sampler == original.sampler);
	CHECK(first.state == original.state);
	CHECK(first.baseColourFactor == original.baseColourFactor);
	CHECK(first.metallicFactor == original.metallicFactor);
	CHECK(first.roughnessFactor == original.roughnessFactor);
	CHECK(first.emissiveFactor == original.emissiveFactor);
	CHECK(first.emissiveStrength == original.emissiveStrength);
	CHECK(first.normalScale == original.normalScale);
	CHECK(first.occlusionStrength == original.occlusionStrength);
	CHECK(first.ambientColour == original.ambientColour);
	CHECK(first.specularColour == original.specularColour);
	CHECK(first.transparentColour == original.transparentColour);
	CHECK(first.reflectiveColour == original.reflectiveColour);
	CHECK(first.reflectivity == original.reflectivity);
	CHECK(first.shininess == original.shininess);
	CHECK(first.shininessStrength == original.shininessStrength);
	CHECK(first.shadingModel == original.shadingModel);
	CHECK(first.clearcoatFactor == original.clearcoatFactor);
	CHECK(first.clearcoatRoughness == original.clearcoatRoughness);
	CHECK(first.clearcoatNormalScale == original.clearcoatNormalScale);
	CHECK(first.sheenColourFactor == original.sheenColourFactor);
	CHECK(first.sheenRoughness == original.sheenRoughness);
	CHECK(first.transmissionFactor == original.transmissionFactor);
	CHECK(first.thicknessFactor == original.thicknessFactor);
	CHECK(std::isinf(first.attenuationDistance));
	CHECK(first.attenuationColour == original.attenuationColour);
	CHECK(first.ior == original.ior);
	CHECK(first.iridescenceFactor == original.iridescenceFactor);
	CHECK(first.iridescenceIor == original.iridescenceIor);
	CHECK(first.iridescenceThicknessMinimum == original.iridescenceThicknessMinimum);
	CHECK(first.iridescenceThicknessMaximum == original.iridescenceThicknessMaximum);
	CHECK(first.anisotropyStrength == original.anisotropyStrength);
	CHECK(first.anisotropyRotation == original.anisotropyRotation);
	CHECK(first.dispersion == original.dispersion);
	CHECK(first.specularFactor == original.specularFactor);
	CHECK(first.specularColourFactor == original.specularColourFactor);
	CHECK(first.scatterStrength == original.scatterStrength);
	CHECK(first.multiscatterColourFactor == original.multiscatterColourFactor);
	CHECK(first.scatterAnisotropy == original.scatterAnisotropy);
	CHECK(first.heightScale == original.heightScale);
	CHECK(first.detailStrength == original.detailStrength);
	CHECK(first.detailScale == original.detailScale);
	CHECK(first.detailNormalStrength == original.detailNormalStrength);
	CHECK(first.detailNormalBlend == original.detailNormalBlend);
	CHECK(first.texturePaths == original.texturePaths);
	for (std::size_t index = 0; index < TextureSlotCount; ++index)
		CHECK(sameBinding(original.textures[index], first.textures[index], original.texturePaths,
						  first.texturePaths));
	REQUIRE(first.textureLayers.size() == original.textureLayers.size());
	CHECK(first.textureLayers.front().slot == original.textureLayers.front().slot);
	CHECK(sameBinding(original.textureLayers.front().binding, first.textureLayers.front().binding,
					  original.texturePaths, first.texturePaths));
	REQUIRE(first.stages.size() == 1);
	const MaterialStage& parsedStage = first.stages.front();
	const MaterialStage& originalStage = original.stages.front();
	CHECK(sameBinding(originalStage.texture, parsedStage.texture, original.texturePaths,
					  first.texturePaths));
	CHECK(parsedStage.animationFrames == originalStage.animationFrames);
	CHECK(parsedStage.animationFps == originalStage.animationFps);
	CHECK(parsedStage.uvSource == originalStage.uvSource);
	CHECK(parsedStage.uvModifiers.size() == originalStage.uvModifiers.size());
	CHECK(parsedStage.uvModifiers[0].kind == originalStage.uvModifiers[0].kind);
	CHECK(parsedStage.uvModifiers[1].kind == originalStage.uvModifiers[1].kind);
	CHECK(parsedStage.colour.source == originalStage.colour.source);
	CHECK(parsedStage.colour.exact == originalStage.colour.exact);
	CHECK(parsedStage.alpha.source == originalStage.alpha.source);
	CHECK(parsedStage.alpha.constant == originalStage.alpha.constant);
	CHECK(parsedStage.deforms.size() == originalStage.deforms.size());
	CHECK(parsedStage.deforms[0].kind == originalStage.deforms[0].kind);
	CHECK(parsedStage.deforms[1].kind == originalStage.deforms[1].kind);
	CHECK(parsedStage.blend == originalStage.blend);
	CHECK(parsedStage.depthWrite == originalStage.depthWrite);

	std::ostringstream secondText;
	writeSurfaceScripts(secondText, std::span<const SurfaceScript>(&first, 1));
	CHECK(secondText.str() == firstText.str());
}

TEST_CASE("Texture paths are rebuilt in canonical writer order", "[material][script]")
{
	const std::string text = R"lss(
textures/path_order
{
    // comments disappear, and the source orders the slots backwards
    textureSlot opacity
    {
        texture "opacity.png"
    }
    textureSlot baseColour
    {
        texture "base.png"
    }
    textureLayer baseColour 1
    {
        texture "detail.png"
    }
    stage
    {
        texture "stage.png"
        textureAnimation "frame_a.png" "frame_b.png" 8
    }
}
)lss";
	std::istringstream input(text);
	std::vector<SurfaceScript> first;
	std::vector<ScriptDiagnostic> diagnostics;
	REQUIRE(parseSurfaceScripts(input, first, &diagnostics));
	REQUIRE(diagnostics.empty());
	REQUIRE(first.size() == 1);
	CHECK(first.front().texturePaths == std::vector<std::string> { "base.png", "opacity.png",
																						 "detail.png", "stage.png",
																						 "frame_a.png", "frame_b.png" });
	std::ostringstream written;
	writeSurfaceScripts(written, first);
	CHECK(written.str().find("//") == std::string::npos);
	std::istringstream secondInput(written.str());
	std::vector<SurfaceScript> second;
	REQUIRE(parseSurfaceScripts(secondInput, second, &diagnostics));
	REQUIRE(diagnostics.empty());
	REQUIRE(second.size() == 1);
	CHECK(second.front().texturePaths == first.front().texturePaths);
	std::ostringstream writtenAgain;
	writeSurfaceScripts(writtenAgain, second);
	CHECK(writtenAgain.str() == written.str());
}

namespace {

namespace fs = std::filesystem;

/// @brief Reads a whole text file.
/// @param path File to read.
/// @return The file's contents, or an empty string when it cannot be opened.
std::string readTextFile(const fs::path& path)
{
	std::ifstream stream(path, std::ios::binary);
	if (!stream)
		return {};
	return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

/// @brief Every ```` ```lss ```` fenced block of a Markdown document, in file order.
/// @param text The document.
/// @return The blocks, without their fences.
std::vector<std::string> lssBlocks(const std::string& text)
{
	std::vector<std::string> blocks;
	std::string current;
	bool inFence = false;
	bool capture = false;
	for (std::size_t at = 0; at <= text.size();) {
		const std::size_t end = text.find('\n', at);
		const std::string line =
			text.substr(at, end == std::string::npos ? std::string::npos : end - at);
		if (line.rfind("```", 0) == 0) {
			if (!inFence) {
				inFence = true;
				capture = line == "```lss";
			} else {
				inFence = false;
				if (capture) {
					blocks.push_back(current);
					current.clear();
				}
				capture = false;
			}
		} else if (inFence && capture) {
			current += line;
			current += '\n';
		}
		if (end == std::string::npos)
			break;
		at = end + 1;
	}
	return blocks;
}

} // namespace

TEST_CASE("The tutorial's example surfaces parse and write back canonically",
		  "[material][script][docs]")
{
	// The `.lss` examples in `docs/graphics/MATERIALS.md` §3.3 are complete surfaces, and they
	// are parsed here rather than trusted: a directive renamed in the parser must not leave the
	// tutorial teaching a spelling that no longer works.
	const fs::path note = fs::path(UNITTESTS_SOURCE_ROOT) / "docs" / "graphics" / "MATERIALS.md";
	const std::vector<std::string> blocks = lssBlocks(readTextFile(note));
	REQUIRE(blocks.size() >= 9);
	for (const std::string& block : blocks) {
		INFO("example: " << block.substr(0, block.find('\n')));
		std::istringstream input(block);
		std::vector<SurfaceScript> surfaces;
		std::vector<ScriptDiagnostic> diagnostics;
		REQUIRE(parseSurfaceScripts(input, surfaces, &diagnostics));
		REQUIRE(diagnostics.empty());
		REQUIRE(surfaces.size() == 1);
		// The writer's output of an example must itself be a fixed point, so the canonical form
		// the note shows for the converted Quake surface is the one the writer really produces.
		std::ostringstream written;
		writeSurfaceScripts(written, surfaces);
		std::istringstream againInput(written.str());
		std::vector<SurfaceScript> again;
		REQUIRE(parseSurfaceScripts(againInput, again, &diagnostics));
		REQUIRE(diagnostics.empty());
		std::ostringstream writtenAgain;
		writeSurfaceScripts(writtenAgain, again);
		CHECK(writtenAgain.str() == written.str());
	}
}
