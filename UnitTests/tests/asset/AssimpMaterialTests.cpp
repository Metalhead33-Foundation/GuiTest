/**
 * @file AssimpMaterialTests.cpp
 * @brief Checks the Assimp `aiMaterial` bridge: legacy Phong fields, state and texture stacks.
 *
 * The test builds an `aiMaterial` in memory with the `AI_MATKEY_*` properties this tree maps,
 * then verifies that every property reaches the unified model instead of being dropped at the
 * Assimp boundary.
 */
#include <assimp/material.h>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Asset/LteAssimpMaterial.hpp>
#include <string>
#include <vector>

namespace {

using namespace Lotte::Asset;
using namespace Lotte::Material;

/// @brief Adds a colour property to an in-memory Assimp material.
void addColour(aiMaterial& material, const aiColor3D& colour, const char* key, unsigned int type,
			   unsigned int index)
{
	REQUIRE(material.AddProperty(&colour, 1, key, type, index) == AI_SUCCESS);
}

/// @brief Adds a texture path property to an in-memory Assimp material.
void addTexture(aiMaterial& material, aiTextureType type, unsigned int stack, const std::string& path)
{
	aiString value;
	value.Set(path);
	REQUIRE(material.AddProperty(&value, AI_MATKEY_TEXTURE(type, stack)) == AI_SUCCESS);
}

/// @brief Adds an integer property to an in-memory Assimp material.
void addInt(aiMaterial& material, int value, const char* key, unsigned int type, unsigned int index)
{
	REQUIRE(material.AddProperty(&value, 1, key, type, index) == AI_SUCCESS);
}

/// @brief Adds a float property to an in-memory Assimp material.
void addFloat(aiMaterial& material, float value, const char* key, unsigned int type,
			  unsigned int index)
{
	REQUIRE(material.AddProperty(&value, 1, key, type, index) == AI_SUCCESS);
}

} // namespace

TEST_CASE("An aiMaterial keeps its legacy colours, Phong values and state", "[material][assimp]")
{
	aiMaterial source;
	aiString name;
	name.Set("legacy_surface");
	REQUIRE(source.AddProperty(&name, AI_MATKEY_NAME) == AI_SUCCESS);

	addColour(source, aiColor3D(0.2f, 0.4f, 0.6f), AI_MATKEY_COLOR_DIFFUSE);
	addColour(source, aiColor3D(0.9f, 0.8f, 0.7f), AI_MATKEY_COLOR_SPECULAR);
	addColour(source, aiColor3D(0.1f, 0.2f, 0.3f), AI_MATKEY_COLOR_AMBIENT);
	addColour(source, aiColor3D(0.4f, 0.5f, 0.6f), AI_MATKEY_COLOR_EMISSIVE);
	addColour(source, aiColor3D(0.7f, 0.6f, 0.5f), AI_MATKEY_COLOR_TRANSPARENT);
	addColour(source, aiColor3D(0.3f, 0.2f, 0.1f), AI_MATKEY_COLOR_REFLECTIVE);
	addFloat(source, 0.25f, AI_MATKEY_REFLECTIVITY);
	addFloat(source, 64.0f, AI_MATKEY_SHININESS);
	addFloat(source, 0.5f, AI_MATKEY_SHININESS_STRENGTH);
	addFloat(source, 1.33f, AI_MATKEY_REFRACTI);
	addFloat(source, 0.75f, AI_MATKEY_OPACITY);
	addInt(source, 1, AI_MATKEY_TWOSIDED);
	addInt(source, 1, AI_MATKEY_ENABLE_WIREFRAME);
	addInt(source, static_cast<int>(aiShadingMode_Phong), AI_MATKEY_SHADING_MODEL);
	addInt(source, static_cast<int>(aiBlendMode_Additive), AI_MATKEY_BLEND_FUNC);

	const AssimpMaterialData imported = importAssimpMaterial(source);
	const MaterialDescription& material = imported.material;
	CHECK(material.name == "legacy_surface");
	CHECK(material.baseColourFactor == glm::vec4(0.2f, 0.4f, 0.6f, 0.75f));
	CHECK(material.specularColour == glm::vec3(0.9f, 0.8f, 0.7f));
	CHECK(material.ambientColour == glm::vec3(0.1f, 0.2f, 0.3f));
	CHECK(material.emissiveFactor == glm::vec3(0.4f, 0.5f, 0.6f));
	CHECK(material.transparentColour == glm::vec3(0.7f, 0.6f, 0.5f));
	CHECK(material.reflectiveColour == glm::vec3(0.3f, 0.2f, 0.1f));
	CHECK(material.reflectivity == Catch::Approx(0.25f));
	CHECK(material.shininess == Catch::Approx(64.0f));
	CHECK(material.shininessStrength == Catch::Approx(0.5f));
	CHECK(material.ior == Catch::Approx(1.33f));
	CHECK(material.shadingModel == ShadingModel::Phong);
	CHECK(material.doubleSided);
	CHECK(material.alphaMode == AlphaMode::Blend);
	CHECK(material.state.cull == Kld::CullMode::NoCulling);
	CHECK(material.state.wireframe);
	REQUIRE(material.state.blend.enabled);
	CHECK(material.state.blend.srcColour == Kld::BlendFactor::One);
	CHECK(material.state.blend.dstColour == Kld::BlendFactor::One);
	CHECK_FALSE(material.state.depth.writeEnabled);
	CHECK(material.state.queue == RenderQueue::Transparent);
}

TEST_CASE("An aiMaterial preserves texture stacks and per-layer metadata", "[material][assimp]")
{
	aiMaterial source;
	addTexture(source, aiTextureType_DIFFUSE, 0, "diffuse.png");
	addInt(source, 1, AI_MATKEY_UVWSRC(aiTextureType_DIFFUSE, 0));
	addFloat(source, 0.8f, AI_MATKEY_TEXBLEND(aiTextureType_DIFFUSE, 0));
	addInt(source, static_cast<int>(aiTextureOp_Add), AI_MATKEY_TEXOP(aiTextureType_DIFFUSE, 0));
	addInt(source, static_cast<int>(aiTextureMapping_SPHERE),
		   AI_MATKEY_MAPPING(aiTextureType_DIFFUSE, 0));
	addInt(source, static_cast<int>(aiTextureMapMode_Clamp),
		   AI_MATKEY_MAPPINGMODE_U(aiTextureType_DIFFUSE, 0));
	addInt(source, static_cast<int>(aiTextureMapMode_Mirror),
		   AI_MATKEY_MAPPINGMODE_V(aiTextureType_DIFFUSE, 0));
	addInt(source, aiTextureFlags_Invert | aiTextureFlags_UseAlpha,
		   AI_MATKEY_TEXFLAGS(aiTextureType_DIFFUSE, 0));
	aiVector3D axis(0.0f, 0.0f, 1.0f);
	REQUIRE(source.AddProperty(&axis, 1, AI_MATKEY_TEXMAP_AXIS(aiTextureType_DIFFUSE, 0))
			== AI_SUCCESS);
	aiUVTransform uvTransform;
	uvTransform.mTranslation = aiVector2D(0.25f, 0.5f);
	uvTransform.mScaling = aiVector2D(2.0f, 3.0f);
	uvTransform.mRotation = 0.4f;
	REQUIRE(source.AddProperty(&uvTransform, 1, AI_MATKEY_UVTRANSFORM(aiTextureType_DIFFUSE, 0))
			== AI_SUCCESS);

	addTexture(source, aiTextureType_DIFFUSE, 1, "detail.png");
	addInt(source, static_cast<int>(aiTextureOp_Multiply),
		   AI_MATKEY_TEXOP(aiTextureType_DIFFUSE, 1));
	addTexture(source, aiTextureType_OPACITY, 0, "opacity.png");
	addTexture(source, aiTextureType_SHEEN, 1, "sheen_roughness.png");

	const AssimpMaterialData imported = importAssimpMaterial(source);
	const MaterialDescription& material = imported.material;
	REQUIRE(imported.texturePaths.size() == 4);
	const auto baseIndex = static_cast<std::size_t>(TextureSlot::BaseColour);
	const TextureBinding& base = material.textures[baseIndex];
	REQUIRE(base.isBound());
	CHECK(imported.texturePaths[base.texture] == "diffuse.png");
	CHECK(base.stack == 0);
	CHECK(base.texCoord == 1);
	CHECK(base.factor == Catch::Approx(0.8f));
	CHECK(base.op == TextureOp::Add);
	CHECK(base.mapping == TextureMapping::Sphere);
	CHECK(base.mappingAxis == glm::vec3(0.0f, 0.0f, 1.0f));
	CHECK(base.flags == (textureFlag(TextureFlag::Invert) | textureFlag(TextureFlag::UseAlpha)));
	REQUIRE(base.sampler.has_value());
	CHECK(base.sampler->wrapS == Kld::SamplerWrapping::CLAMP_TO_EDGE);
	CHECK(base.sampler->wrapT == Kld::SamplerWrapping::MIRRORED_REPEAT);
	CHECK(base.transform.enabled);
	CHECK(base.transform.offset == glm::vec2(0.25f, 0.5f));
	CHECK(base.transform.scale == glm::vec2(2.0f, 3.0f));
	CHECK(base.transform.rotation == Catch::Approx(0.4f));

	REQUIRE(material.textureLayers.size() == 1);
	const TextureLayer& detail = material.textureLayers.front();
	CHECK(detail.slot == TextureSlot::BaseColour);
	CHECK(detail.binding.stack == 1);
	CHECK(imported.texturePaths[detail.binding.texture] == "detail.png");
	CHECK(detail.binding.op == TextureOp::Multiply);

	const auto opacityIndex = static_cast<std::size_t>(TextureSlot::Opacity);
	CHECK(imported.texturePaths[material.textures[opacityIndex].texture] == "opacity.png");
	const auto sheenIndex = static_cast<std::size_t>(TextureSlot::SheenRoughness);
	CHECK(imported.texturePaths[material.textures[sheenIndex].texture] == "sheen_roughness.png");
	CHECK(material.textures[sheenIndex].stack == 1);
	CHECK(material.stages.size() == 1);
	CHECK(material.stages.front().texture.texture == base.texture);
}

