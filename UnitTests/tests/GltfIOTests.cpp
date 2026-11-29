/**
 * @file GltfIOTests.cpp
 * @brief Checks the glTF 2.0 import: material conversion, geometry metadata, scene graph,
 *        the version gate and the GLB container.
 *
 * The fixture is written by hand rather than loaded from disk: an import test that depends on
 * a file is a test that fails on a different working directory, and one that quietly passes
 * when the file is missing. The buffer is a data URI of zero bytes, which is valid glTF and
 * enough for every metadata question this layer answers.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Asset/LteGltfIO.hpp>
#include <cstddef>
#include <cstring>
#include <string>
#include <vector>

namespace {

using Lotte::Asset::GltfImportStatus;
using Lotte::Material::AlphaMode;

/// @brief Base64 text of @p byteCount zero bytes.
/// @param byteCount Number of bytes; must be a multiple of three.
/// @return The encoded text.
std::string base64Zeros(std::size_t byteCount)
{
	return std::string((byteCount / 3) * 4, 'A');
}

/// @brief A complete, self-contained glTF 2.0 document used by every test below.
/// @return The document text.
std::string sampleDocument()
{
	std::string json = R"json({
  "asset": { "version": "2.0", "generator": "Lotte UnitTests" },
  "buffers": [ { "byteLength": 144,
                 "uri": "data:application/octet-stream;base64,)json";
	json += base64Zeros(144);
	json += R"json(" } ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0,   "byteLength": 36, "target": 34962 },
    { "buffer": 0, "byteOffset": 36,  "byteLength": 36 },
    { "buffer": 0, "byteOffset": 72,  "byteLength": 24 },
    { "buffer": 0, "byteOffset": 96,  "byteLength": 6,  "target": 34963 },
    { "buffer": 0, "byteOffset": 102, "byteLength": 8 },
    { "buffer": 0, "byteOffset": 110, "byteLength": 32 }
  ],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
      "min": [0.0, 0.0, 0.0], "max": [1.0, 1.0, 0.0] },
    { "bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3" },
    { "bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC2" },
    { "bufferView": 3, "componentType": 5123, "count": 3, "type": "SCALAR" },
    { "bufferView": 4, "componentType": 5126, "count": 2, "type": "SCALAR",
      "min": [0.0], "max": [1.0] },
    { "bufferView": 5, "componentType": 5126, "count": 2, "type": "VEC4" }
  ],
  "images": [ { "uri": "textures/painted.png" } ],
  "samplers": [ { "magFilter": 9729, "minFilter": 9987, "wrapS": 33071, "wrapT": 33648 } ],
  "textures": [ { "sampler": 0, "source": 0 } ],
  "materials": [ {
    "name": "Painted",
    "pbrMetallicRoughness": {
      "baseColorFactor": [0.5, 0.25, 0.125, 1.0],
      "metallicFactor": 0.25,
      "roughnessFactor": 0.75,
      "baseColorTexture": { "index": 0, "texCoord": 0 }
    },
    "normalTexture": { "index": 0, "scale": 0.5 },
    "occlusionTexture": { "index": 0, "strength": 0.25 },
    "emissiveFactor": [1.0, 0.0, 0.0],
    "alphaMode": "BLEND",
    "alphaCutoff": 0.25,
    "doubleSided": true
  } ],
  "meshes": [ { "name": "Quad", "primitives": [ {
    "attributes": { "POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2 },
    "indices": 3,
    "material": 0
  } ] } ],
  "cameras": [ { "type": "perspective",
                 "perspective": { "yfov": 0.7, "znear": 0.1, "zfar": 100.0 } } ],
  "nodes": [
    { "name": "Root", "children": [1], "translation": [1.0, 2.0, 3.0] },
    { "name": "Body", "mesh": 0, "rotation": [0.0, 0.0, 0.7071068, 0.7071068] }
  ],
  "skins": [ { "joints": [0, 1], "skeleton": 0 } ],
  "scenes": [ { "nodes": [0] } ],
  "scene": 0,
  "animations": [ {
    "name": "Spin",
    "channels": [ { "sampler": 0, "target": { "node": 1, "path": "rotation" } } ],
    "samplers": [ { "input": 4, "output": 5, "interpolation": "LINEAR" } ]
  } ]
})json";
	return json;
}

/// @brief Wraps a JSON document in a GLB container.
/// @param json Document text.
/// @return The container bytes.
std::vector<std::byte> makeGlb(std::string json)
{
	while (json.size() % 4 != 0)
		json.push_back(' ');
	const auto totalLength = static_cast<std::uint32_t>(12 + 8 + json.size());
	const auto chunkLength = static_cast<std::uint32_t>(json.size());
	const std::uint32_t chunkType = 0x4E4F534A; // 'JSON'

	std::vector<std::byte> bytes;
	const auto append = [&bytes](const void* data, std::size_t size) {
		const auto* begin = static_cast<const std::byte*>(data);
		bytes.insert(bytes.end(), begin, begin + size);
	};
	const std::uint32_t version = 2;
	append("glTF", 4);
	append(&version, 4);
	append(&totalLength, 4);
	append(&chunkLength, 4);
	append(&chunkType, 4);
	append(json.data(), json.size());
	return bytes;
}

/// @brief Reinterprets text as bytes.
/// @param text Text to view.
/// @return The bytes.
std::vector<std::byte> toBytes(const std::string& text)
{
	std::vector<std::byte> bytes(text.size());
	std::memcpy(bytes.data(), text.data(), text.size());
	return bytes;
}

} // namespace

TEST_CASE("A glTF 2.0 material becomes the unified material", "[gltf][material]")
{
	const auto result = Lotte::Asset::importGltfText(sampleDocument(), "sample");
	REQUIRE(result.ok());
	REQUIRE(result.version.major == 2);
	REQUIRE(result.asset.materials.size() == 1);

	const auto& material = result.asset.materials.front();
	CHECK(material.name == "Painted");
	CHECK(material.alphaMode == AlphaMode::Blend);
	CHECK(material.alphaCutoff == Catch::Approx(0.25f));
	CHECK(material.doubleSided);
	CHECK_FALSE(material.unlit);
	CHECK(material.baseColourFactor.r == Catch::Approx(0.5f));
	CHECK(material.baseColourFactor.a == Catch::Approx(1.0f));
	CHECK(material.metallicFactor == Catch::Approx(0.25f));
	CHECK(material.roughnessFactor == Catch::Approx(0.75f));
	CHECK(material.normalScale == Catch::Approx(0.5f));
	CHECK(material.occlusionStrength == Catch::Approx(0.25f));
	CHECK(material.emissiveFactor.r == Catch::Approx(1.0f));

	// glTF's rules, resolved once: blended means no depth writes, the transparent queue, and
	// `doubleSided` means no culling.
	CHECK(material.state.blend.enabled);
	CHECK(material.state.blend.srcColour == Kld::BlendFactor::SrcAlpha);
	CHECK_FALSE(material.state.depth.writeEnabled);
	CHECK(material.state.queue == Lotte::Material::RenderQueue::Transparent);
	CHECK(material.state.cull == Kld::CullMode::NoCulling);
	CHECK_FALSE(material.state.alphaTest.enabled);

	// Bindings and the sampler each binding resolved to: glTF's per-texture model survives.
	CHECK(Lotte::Material::textureAt(material, Lotte::Material::TextureSlot::BaseColour).texture
		  == 0);
	CHECK(Lotte::Material::textureAt(material, Lotte::Material::TextureSlot::Normal).factor
		  == Catch::Approx(0.5f));
	const auto& sampler = Lotte::Material::samplerFor(material,
													  Lotte::Material::TextureSlot::BaseColour);
	CHECK(sampler.wrapS == Kld::SamplerWrapping::CLAMP_TO_EDGE);
	CHECK(sampler.wrapT == Kld::SamplerWrapping::MIRRORED_REPEAT);
	CHECK(sampler.filtering == Kld::SamplerFiltering::LINEAR_MIPMAP_LINEAR);
	CHECK_FALSE(material.samplerOverride.has_value());

	// The image stays a reference: the importer never decodes pixels.
	REQUIRE(result.asset.images.size() == 1);
	CHECK(result.asset.images.front().source == Lotte::Asset::GltfImageSource::File);
	CHECK(result.asset.images.front().uri == "textures/painted.png");
}

TEST_CASE("glTF keeps one sampler per texture", "[gltf][material]")
{
	const std::string document = R"json({
  "asset": { "version": "2.0" },
  "images": [ { "uri": "a.png" }, { "uri": "b.png" } ],
  "samplers": [
    { "minFilter": 9987, "wrapS": 10497, "wrapT": 10497 },
    { "minFilter": 9728, "wrapS": 33071, "wrapT": 33071 }
  ],
  "textures": [ { "sampler": 0, "source": 0 }, { "sampler": 1, "source": 1 } ],
  "materials": [ {
    "pbrMetallicRoughness": { "baseColorTexture": { "index": 0 } },
    "normalTexture": { "index": 1 }
  } ]
})json";
	const auto result = Lotte::Asset::importGltfText(document);
	REQUIRE(result.ok());
	REQUIRE(result.asset.materials.size() == 1);
	const auto& material = result.asset.materials.front();

	const auto& base = Lotte::Material::samplerFor(material,
												   Lotte::Material::TextureSlot::BaseColour);
	const auto& normal
		= Lotte::Material::samplerFor(material, Lotte::Material::TextureSlot::Normal);
	CHECK(base.wrapS == Kld::SamplerWrapping::REPEAT);
	CHECK(base.filtering == Kld::SamplerFiltering::LINEAR_MIPMAP_LINEAR);
	CHECK(normal.wrapS == Kld::SamplerWrapping::CLAMP_TO_EDGE);
	CHECK(normal.filtering == Kld::SamplerFiltering::NEAREST);
	// The importer must not collapse them into one material-wide sampler.
	CHECK_FALSE(material.samplerOverride.has_value());
}

TEST_CASE("glTF geometry keeps its accessor metadata", "[gltf][geometry]")
{
	const auto result = Lotte::Asset::importGltfText(sampleDocument());
	REQUIRE(result.ok());
	REQUIRE(result.asset.meshes.size() == 1);
	REQUIRE(result.asset.meshes.front().primitives.size() == 1);

	const auto& primitive = result.asset.meshes.front().primitives.front();
	CHECK(primitive.topology == Lotte::Asset::PrimitiveTopology::Triangles);
	CHECK(primitive.material == 0);
	CHECK(primitive.indices == 3);
	REQUIRE(primitive.attributes.size() == 3);
	CHECK(primitive.attributes[0].semantic == Lotte::Asset::VertexSemantic::Position);
	CHECK(primitive.attributes[1].semantic == Lotte::Asset::VertexSemantic::Normal);
	CHECK(primitive.attributes[2].semantic == Lotte::Asset::VertexSemantic::TexCoord);
	CHECK(primitive.attributes[2].set == 0);

	REQUIRE(result.asset.accessors.size() == 6);
	const auto& positions = result.asset.accessors[0];
	CHECK(positions.shape == Lotte::Asset::AccessorShape::Vec3);
	CHECK(positions.component == Lotte::Asset::AccessorComponent::Float);
	CHECK(positions.count == 3);
	CHECK(positions.hasBounds);
	CHECK(positions.maximum.x == Catch::Approx(1.0f));

	const auto& indices = result.asset.accessors[3];
	CHECK(indices.shape == Lotte::Asset::AccessorShape::Scalar);
	CHECK(indices.component == Lotte::Asset::AccessorComponent::Uint16);
	CHECK_FALSE(indices.hasBounds);
}

TEST_CASE("glTF cameras, nodes, skins, scenes and animations arrive", "[gltf][scene]")
{
	const auto result = Lotte::Asset::importGltfText(sampleDocument());
	REQUIRE(result.ok());

	REQUIRE(result.asset.cameras.size() == 1);
	const auto& camera = result.asset.cameras.front();
	CHECK(camera.kind == Lotte::Asset::CameraKind::Perspective);
	CHECK(camera.yfov == Catch::Approx(0.7f));
	CHECK(camera.znear == Catch::Approx(0.1f));
	CHECK(camera.zfar == Catch::Approx(100.0f));

	REQUIRE(result.asset.nodes.size() == 2);
	CHECK(result.asset.nodes[0].name == "Root");
	REQUIRE(result.asset.nodes[0].children.size() == 1);
	REQUIRE(result.asset.nodes[0].children.front() == 1);
	CHECK(result.asset.nodes[0].translation.y == Catch::Approx(2.0f));
	CHECK(result.asset.nodes[1].mesh == 0);
	CHECK(result.asset.nodes[1].rotation.w == Catch::Approx(0.7071068f).margin(1e-4f));

	REQUIRE(result.asset.skins.size() == 1);
	REQUIRE(result.asset.skins.front().joints.size() == 2);
	CHECK(result.asset.skins.front().skeleton == 0);
	CHECK(result.asset.hasSkins());

	REQUIRE(result.asset.scenes.size() == 1);
	REQUIRE(result.asset.scenes.front().roots.size() == 1);
	CHECK(result.asset.scenes.front().roots.front() == 0);
	CHECK(result.asset.defaultScene == 0);

	// Animations are counted, not imported: their data is deferred on purpose.
	CHECK(result.asset.hasAnimations());
	REQUIRE(result.asset.animations.size() == 1);
	CHECK(result.asset.animations.front().name == "Spin");
	CHECK(result.asset.animations.front().channelCount == 1);
	CHECK(result.asset.animations.front().samplerCount == 1);
}

TEST_CASE("glTF 1.0 is detected and refused by name", "[gltf][version]")
{
	const std::string document = R"json({
  "asset": { "version": "1.0" },
  "materials": [ { "technique": "technique0",
                   "values": { "diffuse": [1.0, 0.0, 0.0, 1.0] } } ]
})json";
	const auto result = Lotte::Asset::importGltfText(document);
	CHECK_FALSE(result.ok());
	CHECK(result.status == GltfImportStatus::UnsupportedVersion);
	CHECK(result.version.major == 1);
	CHECK(result.message.find("2.0") != std::string::npos);

	CHECK(Lotte::Asset::detectGltfVersion(R"json({"asset":{"version":"1.0"}})json").major == 1);
}

TEST_CASE("An empty or malformed document is reported, not thrown", "[gltf][version]")
{
	const auto empty = Lotte::Asset::importGltfText("");
	CHECK(empty.status == GltfImportStatus::EmptyInput);
	CHECK_FALSE(empty.ok());

	const auto emptyBytes = Lotte::Asset::importGltf({});
	CHECK(emptyBytes.status == GltfImportStatus::EmptyInput);

	const std::string garbage = "this is not a glTF document";
	const auto malformed = Lotte::Asset::importGltfText(garbage);
	CHECK_FALSE(malformed.ok());
	CHECK(malformed.status == GltfImportStatus::ParseError);
	CHECK_FALSE(malformed.message.empty());
}

TEST_CASE("A GLB container imports like its JSON", "[gltf][glb]")
{
	const std::string json = sampleDocument();
	const std::vector<std::byte> glb = makeGlb(json);

	CHECK(Lotte::Asset::detectGltfVersion(glb).major == 2);
	const auto result = Lotte::Asset::importGltf(glb, "packed");
	REQUIRE(result.ok());
	CHECK(result.asset.name == "packed");
	REQUIRE(result.asset.materials.size() == 1);
	REQUIRE(result.asset.meshes.size() == 1);

	// The same document read as bytes must agree, which is the point of one model.
	const auto fromBytes = Lotte::Asset::importGltf(toBytes(json));
	REQUIRE(fromBytes.ok());
	CHECK(fromBytes.asset.materials.size() == result.asset.materials.size());
	CHECK(fromBytes.asset.accessors.size() == result.asset.accessors.size());
}


