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
#include <Lotte/Asset/LteGltfMesh.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <cstddef>
#include <cstring>
#include <initializer_list>
#include <span>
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

/// @brief Base64-encodes bytes, as a glTF data URI needs.
/// @param bytes Bytes to encode.
/// @return The encoded text.
std::string encodeBase64(std::span<const std::byte> bytes)
{
	static constexpr char kTable[]
		= "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	std::string text;
	text.reserve((bytes.size() + 2) / 3 * 4);
	std::size_t index = 0;
	for (; index + 2 < bytes.size(); index += 3) {
		const auto a = std::to_integer<unsigned>(bytes[index]);
		const auto b = std::to_integer<unsigned>(bytes[index + 1]);
		const auto c = std::to_integer<unsigned>(bytes[index + 2]);
		text.push_back(kTable[a >> 2]);
		text.push_back(kTable[((a & 0x03u) << 4) | (b >> 4)]);
		text.push_back(kTable[((b & 0x0Fu) << 2) | (c >> 6)]);
		text.push_back(kTable[c & 0x3Fu]);
	}
	const std::size_t rest = bytes.size() - index;
	if (rest == 1) {
		const auto a = std::to_integer<unsigned>(bytes[index]);
		text.push_back(kTable[a >> 2]);
		text.push_back(kTable[(a & 0x03u) << 4]);
		text += "==";
	} else if (rest == 2) {
		const auto a = std::to_integer<unsigned>(bytes[index]);
		const auto b = std::to_integer<unsigned>(bytes[index + 1]);
		text.push_back(kTable[a >> 2]);
		text.push_back(kTable[((a & 0x03u) << 4) | (b >> 4)]);
		text.push_back(kTable[(b & 0x0Fu) << 2]);
		text.push_back('=');
	}
	return text;
}

/// @brief Appends floats to a byte vector.
/// @param bytes Destination.
/// @param values Floats to append.
void appendFloats(std::vector<std::byte>& bytes, std::initializer_list<float> values)
{
	for (const float value : values) {
		std::byte raw[4] {};
		std::memcpy(raw, &value, 4);
		bytes.insert(bytes.end(), raw, raw + 4);
	}
}

/// @brief A triangle with real vertex bytes, so the mesh builder has something to read.
/// @return The document text.
std::string meshDocument()
{
	// layout: positions 3x12 at 0, uvs 3x8 at 36, indices 3x2 at 60 = 66 bytes.
	std::vector<std::byte> buffer;
	appendFloats(buffer, { 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f });
	appendFloats(buffer, { 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f });
	const std::uint16_t indices[3] { 0, 1, 2 };
	for (const std::uint16_t index : indices) {
		std::byte raw[2] {};
		std::memcpy(raw, &index, 2);
		buffer.insert(buffer.end(), raw, raw + 2);
	}
	REQUIRE(buffer.size() == 66);

	std::string json = R"json({
  "asset": { "version": "2.0" },
  "buffers": [ { "byteLength": 66,
                 "uri": "data:application/octet-stream;base64,)json";
	json += encodeBase64(buffer);
	json += R"json(" } ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0,  "byteLength": 36, "target": 34962 },
    { "buffer": 0, "byteOffset": 36, "byteLength": 24, "target": 34962 },
    { "buffer": 0, "byteOffset": 60, "byteLength": 6,  "target": 34963 }
  ],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
      "min": [0.0, 0.0, 0.0], "max": [1.0, 1.0, 0.0] },
    { "bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC2" },
    { "bufferView": 2, "componentType": 5123, "count": 3, "type": "SCALAR" }
  ],
  "materials": [ { "name": "plain" } ],
  "meshes": [ { "name": "Triangle", "primitives": [ {
    "attributes": { "POSITION": 0, "TEXCOORD_0": 1 },
    "indices": 2,
    "material": 0
  } ] } ]
})json";
	return json;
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

TEST_CASE("EXT_mesh_gpu_instancing keeps its accessor indices on the node", "[gltf][instancing]")
{
const std::string document = R"json({
  "asset": { "version": "2.0" },
  "extensionsUsed": [ "EXT_mesh_gpu_instancing" ],
  "accessors": [
    { "componentType": 5126, "count": 3, "type": "VEC3" },
    { "componentType": 5126, "count": 3, "type": "VEC4" },
    { "componentType": 5126, "count": 3, "type": "VEC3" },
    { "componentType": 5126, "count": 3, "type": "VEC3" }
  ],
  "meshes": [ { "primitives": [ { "attributes": { "POSITION": 3 } } ] } ],
  "nodes": [
    { "name": "Instanced", "mesh": 0,
      "extensions": { "EXT_mesh_gpu_instancing": { "attributes": {
        "TRANSLATION": 0, "ROTATION": 1, "SCALE": 2 } } } },
    { "name": "Plain", "mesh": 0 }
  ],
  "scenes": [ { "nodes": [ 0, 1 ] } ]
})json";
const auto result = Lotte::Asset::importGltfText(document);
REQUIRE(result.ok());
REQUIRE(result.asset.nodes.size() == 2);
const auto& instanced = result.asset.nodes[0];
CHECK(instanced.instanced);
CHECK(instanced.instancing.any());
CHECK(instanced.instancing.translation == 0u);
CHECK(instanced.instancing.rotation == 1u);
CHECK(instanced.instancing.scale == 2u);
// The accessors themselves are imported like any other: three instances, one per attribute.
REQUIRE(result.asset.accessors.size() == 4);
CHECK(result.asset.accessors[0].count == 3u);
CHECK(result.asset.accessors[0].shape == Lotte::Asset::AccessorShape::Vec3);
CHECK(result.asset.accessors[1].shape == Lotte::Asset::AccessorShape::Vec4);
// A node without the extension carries none of it.
const auto& plain = result.asset.nodes[1];
CHECK_FALSE(plain.instanced);
CHECK_FALSE(plain.instancing.any());
CHECK(plain.instancing.translation == Lotte::Material::NoIndex);
CHECK(plain.instancing.rotation == Lotte::Material::NoIndex);
CHECK(plain.instancing.scale == Lotte::Material::NoIndex);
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

	// Animations keep their keyframes in the buffers; the importer gives the channel table.
	CHECK(result.asset.hasAnimations());
	REQUIRE(result.asset.animations.size() == 1);
	CHECK(result.asset.animations.front().name == "Spin");
	CHECK(result.asset.animations.front().channelCount == 1);
	CHECK(result.asset.animations.front().samplerCount == 1);
	REQUIRE(result.asset.animationClips.size() == 1);
	REQUIRE(result.asset.animationClips.front().channels.size() == 1);
	const auto& channel = result.asset.animationClips.front().channels.front();
	CHECK(channel.node == 1);
	CHECK(channel.path == Lotte::Asset::GltfAnimationPath::Rotation);
	CHECK(channel.interpolation == Lotte::Asset::GltfAnimationInterpolation::Linear);
	CHECK(channel.inputAccessor == 4);
	CHECK(channel.outputAccessor == 5);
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

TEST_CASE("KHR_texture_basisu is gated by name without a transcoder", "[gltf][extensions]")
{
	const std::string required = R"json({
  "asset": { "version": "2.0" },
  "extensionsUsed": [ "KHR_texture_basisu" ],
  "extensionsRequired": [ "KHR_texture_basisu" ],
  "images": [ { "mimeType": "image/ktx2", "uri": "a.ktx2" } ],
  "textures": [ { "source": 0 } ]
})json";
	const auto requiredResult = Lotte::Asset::importGltfText(required);
	CHECK_FALSE(requiredResult.ok());
	CHECK(requiredResult.status == GltfImportStatus::UnsupportedExtension);
	CHECK(requiredResult.message.find("KHR_texture_basisu") != std::string::npos);
	CHECK(requiredResult.message.find("Basis Universal") != std::string::npos);

	const std::string fallback = R"json({
  "asset": { "version": "2.0" },
  "extensionsUsed": [ "KHR_texture_basisu" ],
  "images": [ { "mimeType": "image/png", "uri": "a.png" },
              { "mimeType": "image/ktx2", "uri": "a.ktx2" } ],
  "textures": [ { "source": 0,
                  "extensions": { "KHR_texture_basisu": { "source": 1 } } } ]
})json";
	const auto fallbackResult = Lotte::Asset::importGltfText(fallback);
	CHECK(fallbackResult.ok());
	CHECK(std::find(fallbackResult.asset.extensionsUsed.begin(),
			  fallbackResult.asset.extensionsUsed.end(), "KHR_texture_basisu")
		!= fallbackResult.asset.extensionsUsed.end());

	const std::string noFallback = R"json({
  "asset": { "version": "2.0" },
  "extensionsUsed": [ "KHR_texture_basisu" ],
  "images": [ { "mimeType": "image/ktx2", "uri": "a.ktx2" } ],
  "textures": [ { "extensions": { "KHR_texture_basisu": { "source": 0 } } } ]
})json";
	const auto noFallbackResult = Lotte::Asset::importGltfText(noFallback);
	CHECK_FALSE(noFallbackResult.ok());
	CHECK(noFallbackResult.status == GltfImportStatus::UnsupportedExtension);
	CHECK(noFallbackResult.message.find("texture 0") != std::string::npos);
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

TEST_CASE("glTF accessors become a channel-described mesh", "[gltf][mesh]")
{
	const auto result = Lotte::Asset::importGltfText(meshDocument());
	REQUIRE(result.ok());
	REQUIRE(result.asset.hasBuffers());
	REQUIRE(result.asset.bufferViews.size() == 3);

	const auto meshes = Lotte::Asset::buildMeshes(result.asset);
	REQUIRE(meshes.size() == 1);
	const auto& mesh = meshes.front();
	CHECK(mesh.name() == "Triangle#0");
	// The layout derives from the attributes the document has, not from a fixed struct.
	CHECK(mesh.vertexLayout().stride() == 20); // F32x3 + F32x2
	CHECK(mesh.vertexCount() == 3);
	CHECK(mesh.indexCount() == 3);
	REQUIRE(mesh.submeshes().size() == 1);
	CHECK(mesh.submeshes()[0].material == 0);

	float out[4] {};
	REQUIRE(mesh.vertexChannel(1, Lotte::Gfx::VertexChannel::Position, out) == 3);
	CHECK(out[0] == Catch::Approx(1.0f));
	CHECK(out[1] == Catch::Approx(0.0f));
	REQUIRE(mesh.vertexChannel(2, Lotte::Gfx::VertexChannel::TexCoord0, out) == 2);
	CHECK(out[1] == Catch::Approx(1.0f));
	CHECK(mesh.indices()[2] == 2);

	// The same document, packed: the formats are a policy, not a fact of the importer.
	Lotte::Asset::GltfMeshOptions packed;
	packed.positionFormat = Kld::F3x16;
	packed.texCoordFormat = Kld::F2x16;
	const auto repacked = Lotte::Asset::buildMeshes(result.asset, packed);
	REQUIRE(repacked.size() == 1);
	CHECK(repacked.front().vertexLayout().stride() == 12); // 6 aligned to 8, + 4
	REQUIRE(repacked.front().vertexChannel(0, Lotte::Gfx::VertexChannel::Position, out) == 3);
	CHECK(out[0] == Catch::Approx(0.0f));
}

TEST_CASE("A skin without bind matrices yields the joint world transforms", "[gltf][skin]")
{
	const auto result = Lotte::Asset::importGltfText(sampleDocument());
	REQUIRE(result.ok());
	REQUIRE(result.asset.skins.size() == 1);

	const std::vector<glm::mat4> worlds {
		glm::mat4(1.0f), glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 1.0f, 0.0f))
	};
	Lotte::Gfx::SkinPalette palette;
	std::string error;
	REQUIRE(Lotte::Asset::buildSkinPalette(result.asset, 0, worlds, palette, &error));
	CHECK(error.empty());
	CHECK(palette.jointCount() == 2);
	CHECK(palette.matrices()[1][3].y == Catch::Approx(1.0f));

	// Refusals, not crashes: a skin that does not exist, and too few joint transforms.
	CHECK_FALSE(Lotte::Asset::buildSkinPalette(result.asset, 9, worlds, palette, &error));
	CHECK_FALSE(error.empty());
	error.clear();
	CHECK_FALSE(Lotte::Asset::buildSkinPalette(result.asset, 0, {}, palette, &error));
	CHECK_FALSE(error.empty());

	// The bind matrices themselves: the same reader a scene-side skin node uses. This document
	// omits the accessor, which the specification defines as identity per joint.
	error.clear();
	std::vector<glm::mat4> inverseBinds;
	REQUIRE(Lotte::Asset::readInverseBindMatrices(result.asset, 0, inverseBinds, &error));
	CHECK(error.empty());
	REQUIRE(inverseBinds.size() == 2u);
	CHECK(inverseBinds[0] == glm::mat4(1.0f));
	CHECK(inverseBinds[1] == glm::mat4(1.0f));
	CHECK_FALSE(Lotte::Asset::readInverseBindMatrices(result.asset, 9, inverseBinds, &error));
	CHECK_FALSE(error.empty());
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



TEST_CASE("glTF material extensions import factors, textures and defaults", "[gltf][material]")
{
	const std::string document = R"json({
  "asset": { "version": "2.0" },
  "extensionsUsed": [
    "KHR_materials_clearcoat", "KHR_materials_sheen", "KHR_materials_transmission",
    "KHR_materials_volume", "KHR_materials_iridescence", "KHR_materials_anisotropy",
    "KHR_materials_dispersion", "KHR_materials_ior", "KHR_materials_specular"
  ],
  "images": [ { "uri": "t.png" } ],
  "textures": [ { "source": 0 } ],
  "materials": [ {
    "name": "Extended",
    "extensions": {
      "KHR_materials_clearcoat": {
        "clearcoatFactor": 0.8, "clearcoatTexture": { "index": 0 },
        "clearcoatRoughnessFactor": 0.2, "clearcoatRoughnessTexture": { "index": 0 },
        "clearcoatNormalTexture": { "index": 0, "scale": 0.6 }
      },
      "KHR_materials_sheen": {
        "sheenColorFactor": [0.2, 0.1, 0.05], "sheenColorTexture": { "index": 0 },
        "sheenRoughnessFactor": 0.4, "sheenRoughnessTexture": { "index": 0 }
      },
      "KHR_materials_transmission": {
        "transmissionFactor": 0.9, "transmissionTexture": { "index": 0 }
      },
      "KHR_materials_volume": {
        "thicknessFactor": 2.0, "thicknessTexture": { "index": 0 },
        "attenuationDistance": 5.0, "attenuationColor": [0.9, 0.8, 0.7]
      },
      "KHR_materials_ior": { "ior": 1.33 },
      "KHR_materials_iridescence": {
        "iridescenceFactor": 0.5, "iridescenceTexture": { "index": 0 },
        "iridescenceIor": 1.4, "iridescenceThicknessMinimum": 120,
        "iridescenceThicknessMaximum": 320, "iridescenceThicknessTexture": { "index": 0 }
      },
      "KHR_materials_anisotropy": {
        "anisotropyStrength": 0.7, "anisotropyRotation": 0.4,
        "anisotropyTexture": { "index": 0 }
      },
      "KHR_materials_dispersion": { "dispersion": 0.15 },
      "KHR_materials_specular": {
        "specularFactor": 0.5, "specularTexture": { "index": 0 },
        "specularColorFactor": [0.9, 0.8, 0.7], "specularColorTexture": { "index": 0 }
      }
    }
  } ]
})json";
	const auto result = Lotte::Asset::importGltfText(document, "extensions");
	REQUIRE(result.ok());
	REQUIRE(result.asset.materials.size() == 1);
	const auto& material = result.asset.materials.front();
	const auto& ext = material;
	CHECK(ext.clearcoatFactor == Catch::Approx(0.8f));
	CHECK(ext.clearcoatRoughness == Catch::Approx(0.2f));
	CHECK(ext.clearcoatNormalScale == Catch::Approx(0.6f));
	CHECK(ext.sheenColourFactor == glm::vec3(0.2f, 0.1f, 0.05f));
	CHECK(ext.sheenRoughness == Catch::Approx(0.4f));
	CHECK(ext.transmissionFactor == Catch::Approx(0.9f));
	CHECK(ext.thicknessFactor == Catch::Approx(2.0f));
	CHECK(ext.attenuationDistance == Catch::Approx(5.0f));
	CHECK(ext.attenuationColour == glm::vec3(0.9f, 0.8f, 0.7f));
	CHECK(ext.ior == Catch::Approx(1.33f));
	CHECK(ext.iridescenceFactor == Catch::Approx(0.5f));
	CHECK(ext.iridescenceIor == Catch::Approx(1.4f));
	CHECK(ext.iridescenceThicknessMinimum == Catch::Approx(120.0f));
	CHECK(ext.iridescenceThicknessMaximum == Catch::Approx(320.0f));
	CHECK(ext.anisotropyStrength == Catch::Approx(0.7f));
	CHECK(ext.anisotropyRotation == Catch::Approx(0.4f));
	CHECK(ext.dispersion == Catch::Approx(0.15f));
	CHECK(ext.specularFactor == Catch::Approx(0.5f));
	CHECK(ext.specularColourFactor == glm::vec3(0.9f, 0.8f, 0.7f));
	CHECK(ext.has(Lotte::Material::MaterialFeature::Clearcoat));
	CHECK(ext.has(Lotte::Material::MaterialFeature::Ior));

	const auto bound = [&material](Lotte::Material::TextureSlot slot) {
		return Lotte::Material::textureAt(material, slot).isBound();
	};
	CHECK(bound(Lotte::Material::TextureSlot::Clearcoat));
	CHECK(bound(Lotte::Material::TextureSlot::ClearcoatRoughness));
	CHECK(bound(Lotte::Material::TextureSlot::ClearcoatNormal));
	CHECK(bound(Lotte::Material::TextureSlot::SheenColour));
	CHECK(bound(Lotte::Material::TextureSlot::SheenRoughness));
	CHECK(bound(Lotte::Material::TextureSlot::Transmission));
	CHECK(bound(Lotte::Material::TextureSlot::Thickness));
	CHECK(bound(Lotte::Material::TextureSlot::Iridescence));
	CHECK(bound(Lotte::Material::TextureSlot::IridescenceThickness));
	CHECK(bound(Lotte::Material::TextureSlot::Anisotropy));
	CHECK(bound(Lotte::Material::TextureSlot::Specular));
	CHECK(bound(Lotte::Material::TextureSlot::SpecularColour));
}

