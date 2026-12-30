#include "GltfSceneView.hpp"
#include <Elvavena/Util/Core/ElvStringUtil.hpp>
#include "SceneView.hpp"
#include "Log.hpp"

#include <Gltf/LteGltfMesh.hpp>
#include <Jkl/LteJklArchive.hpp>
#include <Procedural/LteProceduralMaterialEval.hpp>
#include <Lotte/Asset/LteVisemeFormat.hpp>
#include <Lotte/Asset/LteVisemeMap.hpp>
#include <Lotte/GFX/LteCamera.hpp>
#include <Lotte/GFX/LteScreenSpace.hpp>
#include <Elvavena/Util/Math/ElvRay.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteImageDecode.hpp>
#include <Lotte/GFX/LteKaldiContext.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Lotte/GFX/LteVertexFormat.hpp>
#include <SpirvAsm/Graph/BuiltinGroups.hpp>
#include <Elvavena/Util/Math/ElvFrustum.hpp>
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Euphemy/Media/Image/EuphImage.hpp>
#include <Euphemy/Media/Image/EuphImageConvert.hpp>
#include <Euphemy/Media/Image/EuphImageDecodeTarget.hpp>
#include <Kaldi/KldCommandBuffer.hpp>
#include <nlohmann/json.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace Sandbox {

namespace {

using Lotte::Gfx::MeshData;
using Lotte::Gfx::MeshView;
using Lotte::Gfx::VertexChannel;
using Lotte::Gfx::VertexLayout;

/// @brief `pi` is not used, but the camera's pitch clamp mirrors the floor scene.
constexpr float kPitchLimit = 1.5533431f;

/// @brief Edge length of one point-shadow face tile; the atlas is that times its 3x2 grid.
constexpr std::uint16_t pointShadowFaceSize = 512;

/** @brief The shader/pipeline layout used by the asset pass. */
VertexLayout sceneLayout()
{
	return Lotte::Gfx::VertexLayoutBuilder{}
		.with(VertexChannel::Position)
		.with(VertexChannel::Normal)
		.with(VertexChannel::Tangent)
		.with(VertexChannel::Colour0)
		.with(VertexChannel::TexCoord0)
		.with(VertexChannel::TexCoord1)
		.build();
}

/** @brief Lower-case extension of @p path, without the dot. */
std::string extensionOf(const std::string& path)
{
	const std::size_t dot = path.find_last_of('.');
	if (dot == std::string::npos)
		return {};
	const std::string extension = path.substr(dot + 1);
	return Elv::Util::asciiLower(extension);
}

/** @brief Reads a whole virtual file as UTF-8 text, or an empty string when unreadable. */
std::string readVirtualText(Elv::Io::System& io, const std::string& path)
{
	try {
		Elv::Io::uDevice file = io.openUnique(path.c_str(), Elv::Io::Mode::READ);
		if (!file || !file->isValid())
			return {};
		const std::vector<char> bytes = file->readAllAsVector<char>();
		return std::string(bytes.begin(), bytes.end());
	} catch (const std::exception&) {
		return {};
	}
}

/** @brief Resolves a glTF relative URI against a directory that ends with a separator. */
std::string resolveRelativeUri(const std::string& directory, const std::string& uri)
{
	if (uri.empty() || uri.rfind("data:", 0) == 0 || uri.rfind("http:", 0) == 0
		|| uri.rfind("https:", 0) == 0)
		return {};
	std::string path = uri;
	std::replace(path.begin(), path.end(), '\\', '/');
	while (path.rfind("./", 0) == 0)
		path.erase(0, 2);
	if (!path.empty() && path.front() == '/')
		return path;
	return directory + path;
}

/**
 * @brief Reads one float accessor into vec4 elements (unused components zero).
 * @param asset Document whose buffers were attached.
 * @param accessorIndex Index into @ref Lotte::Asset::GltfAsset::accessors.
 * @return The decoded elements; empty when the accessor is not a readable float view.
 *
 * glTF animation inputs and outputs are FLOAT accessors; vec3 translation/scale values get a
 * zero fourth component and scalar input times live in `.x`.
 */
std::vector<glm::vec4> readFloatAccessor(const Lotte::Asset::GltfAsset& asset,
										std::uint32_t accessorIndex)
{
	std::vector<glm::vec4> values;
	if (accessorIndex >= asset.accessors.size())
		return values;
	const Lotte::Asset::GltfAccessor& accessor = asset.accessors[accessorIndex];
	if (accessor.component != Lotte::Asset::AccessorComponent::Float
		|| accessor.bufferView == Lotte::Material::NoIndex
		|| accessor.bufferView >= asset.bufferViews.size())
		return values;
	std::size_t components = 0;
	switch (accessor.shape) {
		case Lotte::Asset::AccessorShape::Scalar: components = 1; break;
		case Lotte::Asset::AccessorShape::Vec2: components = 2; break;
		case Lotte::Asset::AccessorShape::Vec3: components = 3; break;
		case Lotte::Asset::AccessorShape::Vec4: components = 4; break;
		default: return values;
	}
	const Lotte::Asset::GltfBufferView& view = asset.bufferViews[accessor.bufferView];
	if (view.buffer >= asset.buffers.size())
		return values;
	const std::vector<std::byte>& bytes = asset.buffers[view.buffer];
	const std::size_t elementBytes = components * sizeof(float);
	const std::size_t stride = view.hasByteStride ? std::size_t(view.byteStride) : elementBytes;
	if (stride < elementBytes || view.byteLength < elementBytes || accessor.count == 0)
		return values;
	const std::size_t begin = std::size_t(view.byteOffset) + std::size_t(accessor.byteOffset);
	const std::size_t needed = begin + (std::size_t(accessor.count) - 1) * stride + elementBytes;
	if (begin > bytes.size() || needed > bytes.size()
		|| needed > std::size_t(view.byteOffset) + std::size_t(view.byteLength))
		return values;
	values.resize(accessor.count, glm::vec4(0.0f));
	for (std::uint32_t index = 0; index < accessor.count; ++index) {
		float componentsValue[4] { 0.0f, 0.0f, 0.0f, 0.0f };
		std::memcpy(componentsValue, bytes.data() + begin + std::size_t(index) * stride,
			elementBytes);
		values[index] = glm::vec4(componentsValue[0], componentsValue[1],
			componentsValue[2], componentsValue[3]);
	}
	return values;
}

/**
 * @brief Reads a node's `EXT_mesh_gpu_instancing` accessors into world-space instance records.
 * @param asset Document whose buffers were attached.
 * @param node The document node (its @ref Lotte::Asset::GltfNode::instancing accessor indices).
 * @param nodeWorld The node's world transform, which is already baked into the vertex buffer.
 * @return One `Gfx::InstanceRecord` per instance, or empty when the node is not instanced.
 *
 * The document stores one `TRANSLATION` (vec3), `ROTATION` (vec4 xyzw quaternion) and `SCALE`
 * (vec3) per instance; an omitted attribute is its identity value, and the instance count is the
 * shortest present accessor. The geometry this build renders is *world space* (the builder bakes
 * `nodeWorld` into the vertices, and node animation rebuilds them), so the instance matrix is
 * conjugated by the node transform: `nodeWorld * local * inverse(nodeWorld)`. That leaves every
 * other part of the pipeline - bounds, culling, the shadow draw, animation - describing the same
 * world geometry, and the instanced shader applies the record exactly where the copies belong.
 */
std::vector<Lotte::Gfx::InstanceRecord> instanceRecordsOf(const Lotte::Asset::GltfAsset& asset,
		const Lotte::Asset::GltfNode& node, const glm::mat4& nodeWorld)
{
	std::vector<Lotte::Gfx::InstanceRecord> records;
	if (!node.instanced || !node.instancing.any())
		return records;
	const auto read = [&asset](std::uint32_t accessor) {
		return accessor == Lotte::Material::NoIndex ? std::vector<glm::vec4>{}
									 : readFloatAccessor(asset, accessor);
	};
	const std::vector<glm::vec4> translation = read(node.instancing.translation);
	const std::vector<glm::vec4> rotation = read(node.instancing.rotation);
	const std::vector<glm::vec4> scale = read(node.instancing.scale);
	std::size_t count = std::numeric_limits<std::size_t>::max();
	for (const std::vector<glm::vec4>* values : { &translation, &rotation, &scale }) {
		if (!values->empty())
			count = std::min(count, values->size());
	}
	if (count == std::numeric_limits<std::size_t>::max() || count == 0)
		return records;
	const glm::mat4 inverseWorld = glm::inverse(nodeWorld);
	records.resize(count);
	for (std::size_t index = 0; index < count; ++index) {
		const glm::vec3 offset = translation.empty() ? glm::vec3(0.0f)
			: glm::vec3(translation[index]);
		glm::quat orientation(1.0f, 0.0f, 0.0f, 0.0f);
		if (!rotation.empty()) {
			const glm::vec4 value = rotation[index];
			const glm::quat stored(value.w, value.x, value.y, value.z);
			if (glm::dot(stored, stored) > 1e-12f)
				orientation = glm::normalize(stored);
		}
		const glm::vec3 extent = scale.empty() ? glm::vec3(1.0f) : glm::vec3(scale[index]);
		const glm::mat4 local = glm::translate(glm::mat4(1.0f), offset)
			* glm::mat4_cast(orientation) * glm::scale(glm::mat4(1.0f), extent);

		records[index].model = nodeWorld * local * inverseWorld;
		records[index].tint = glm::vec4(1.0f, 1.0f, 1.0f, 1.0f);
	}
	return records;
}

/** @brief Samples a keyframe track at @p time; rotations slerp, others lerp or hold. */
glm::vec4 sampleAnimationTrack(const std::vector<float>& times,
	const std::vector<glm::vec4>& values, float time,
	Lotte::Asset::GltfAnimationInterpolation interpolation, bool rotation)
{
	if (times.empty() || values.empty())
		return glm::vec4(0.0f);
	if (values.size() < times.size())
		return values.back();
	if (time <= times.front())
		return values.front();
	if (time >= times.back())
		return values.back();
	const std::size_t next = static_cast<std::size_t>(
		std::upper_bound(times.begin(), times.end(), time) - times.begin());
	const std::size_t previous = next > 0 ? next - 1u : 0u;
	if (previous >= values.size())
		return values.back();
	const std::size_t current = std::min(next, values.size() - 1u);
	if (interpolation == Lotte::Asset::GltfAnimationInterpolation::Step)
		return values[previous];
	const float span = times[current] - times[previous];
	const float alpha = span > 0.0f
		? std::clamp((time - times[previous]) / span, 0.0f, 1.0f) : 0.0f;
	if (rotation) {
		const glm::quat first = glm::normalize(glm::quat(values[previous].w,
			values[previous].x, values[previous].y, values[previous].z));
		const glm::quat second = glm::normalize(glm::quat(values[current].w,
			values[current].x, values[current].y, values[current].z));
		const glm::quat blended = glm::normalize(glm::slerp(first, second, alpha));
		return glm::vec4(blended.x, blended.y, blended.z, blended.w);
	}
	return glm::mix(values[previous], values[current], alpha);
}

/// @brief Virtual root the Sandbox mounts the BSP map archive at (`Sandbox/main.cpp`); the
///        levels below it (`maps/*.bsp`) join the scene list after every glTF scene.
constexpr const char* kBspRoot = "/rtcw";

/** @brief Names of the virtual directory @p path, sorted; empty when it does not exist. */
std::vector<std::string> listDirectory(Elv::Io::System& io, const std::string& path)
{
	std::vector<std::string> names;
	if (!io.isDirectory(path.c_str()))
		return names;
	io.enumerate(path.c_str(), false,
		[&names](const char* name) { names.emplace_back(name); });
	std::sort(names.begin(), names.end());
	return names;
}

/** @brief A bounded RGBA8 image, used for the first-load texture policy. */
Lotte::Gfx::Rgba8Image downsample(const Lotte::Gfx::Rgba8Image& source, unsigned maxExtent)
{
	const Euph::Media::Image::ImageDimensions& dimensions = source.getDimensions();
	if (dimensions.width == 0 || dimensions.height == 0)
		return source;
	const unsigned width = std::min(dimensions.width, maxExtent);
	const unsigned height = std::min(dimensions.height, maxExtent);
	if (width == dimensions.width && height == dimensions.height)
		return source;
	Lotte::Gfx::Rgba8Image result(width, height);
	const auto input = source.getPixels();
	auto output = result.getPixels();
	for (unsigned y = 0; y < height; ++y) {
		const unsigned y0 = (y * dimensions.height) / height;
		const unsigned y1 = std::max(y0 + 1, ((y + 1) * dimensions.height) / height);
		for (unsigned x = 0; x < width; ++x) {
			const unsigned x0 = (x * dimensions.width) / width;
			const unsigned x1 = std::max(x0 + 1, ((x + 1) * dimensions.width) / width);
			std::uint32_t red = 0;
			std::uint32_t green = 0;
			std::uint32_t blue = 0;
			std::uint32_t alpha = 0;
			std::uint32_t count = 0;
			for (unsigned sy = y0; sy < y1 && sy < dimensions.height; ++sy) {
				for (unsigned sx = x0; sx < x1 && sx < dimensions.width; ++sx) {
					const Euph::Media::Image::PixelRGBA_U8& pixel =
						input[std::size_t(sy) * dimensions.width + sx];
					red += pixel.r;
					green += pixel.g;
					blue += pixel.b;
					alpha += pixel.a;
					++count;
				}
			}
			if (count != 0) {
				Euph::Media::Image::PixelRGBA_U8& pixel = output[std::size_t(y) * width + x];
				pixel.r = static_cast<std::uint8_t>(red / count);
				pixel.g = static_cast<std::uint8_t>(green / count);
				pixel.b = static_cast<std::uint8_t>(blue / count);
				pixel.a = static_cast<std::uint8_t>(alpha / count);
			}
		}
	}
	return result;
}

/** @brief The parent-space transform of one glTF node. */
glm::mat4 localTransform(const Lotte::Asset::GltfNode& node)
{
	return glm::translate(glm::mat4(1.0f), node.translation)
		* glm::mat4_cast(node.rotation)
		* glm::scale(glm::mat4(1.0f), node.scale);
}

/** @brief A neutral material surface block. */
Lotte::Material::SurfaceConstants surfaceOf(const Lotte::Material::MaterialDescription& material)
{
	Lotte::Material::SurfaceConstants surface;
	surface.baseColour = material.baseColourFactor;
	// Use the authored metallic factor; the metallic-roughness map supplies the per-texel B/G
	// values. A material with no map and no explicit factor is still the glTF dielectric default
	// when the caller chooses, but the runtime no longer hardcodes every Sponza surface to metal 0.
	surface.surfaceParameters = glm::fvec4(material.metallicFactor, material.roughnessFactor,
		material.normalScale, material.alphaCutoff);
	surface.emissive = glm::fvec4(material.emissiveFactor, material.emissiveStrength);
	if (material.unlit)
		surface.flags.x |= Lotte::Material::SurfaceConstants::UnlitFlag;
	if (material.alphaMode == Lotte::Material::AlphaMode::Mask)
		surface.flags.y |= Lotte::Material::SurfaceConstants::AlphaTestFlag;
	if (Lotte::Material::textureAt(material, Lotte::Material::TextureSlot::Occlusion).isBound())
		surface.flags.z = 1u;
	// This view renders into the RGBA16F scene target; the HDR chain owns the display transform.
	surface.flags.w = Lotte::Material::SurfaceConstants::HdrOutputFlag;
	return surface;
}

/**
 * @brief Applies a unit's bake rule to one vertex: the node transform, or the joint palette.
 * @param built Primitive the vertex came from; its joints/weights channels are read here.
 * @param vertex Vertex index inside @p built.
 * @param world Node transform, for a static primitive.
 * @param normalMatrix Its cofactor matrix, for a static primitive's normal and tangent.
 * @param palette Skin palette of the skin that binds @p built, or null for the node transform.
 * @param position In: local position. Out: world position.
 * @param normal In: local normal. Out: world normal.
 * @param tangent In: local tangent (`xyz` plus handedness). Out: world tangent.
 *
 * A skinned vertex ignores @p world: glTF's skinning matrices already carry the scene
 * transform, and the referencing node's transform is not applied to a skinned mesh. The blended
 * matrix is applied to the normal and the tangent's `xyz` as `lambert_skinned.vert.hlsl` does -
 * the 3x3 part of the blend, not an inverse transpose - so the CPU bake and the skinned shader
 * path agree on the same pose.
 */
void bakeVertexTransform(const MeshData& built, std::uint32_t vertex, const glm::mat4& world,
	const glm::mat3& normalMatrix, const Lotte::Gfx::SkinPalette* palette, float position[3],
	float normal[3], float tangent[4])
{
	if (palette != nullptr) {
		float joints[4] { 0.0f, 0.0f, 0.0f, 0.0f };
		float weights[4] { 0.0f, 0.0f, 0.0f, 0.0f };
		if (built.vertexChannel(vertex, VertexChannel::Joints0, std::span<float>(joints, 4))
			        == 4u
			&& built.vertexChannel(vertex, VertexChannel::Weights0,
			       std::span<float>(weights, 4)) == 4u) {
			const std::span<const glm::mat4> matrices = palette->matrices();
			glm::mat4 skin(0.0f);
			for (std::size_t influence = 0; influence < 4u; ++influence) {
				if (weights[influence] == 0.0f)
					continue;
				const long index = std::lround(joints[influence]);
				if (index >= 0 && static_cast<std::size_t>(index) < matrices.size())
					skin += matrices[static_cast<std::size_t>(index)]
						* weights[influence];
			}
			const glm::fvec4 skinnedPosition = skin * glm::fvec4(position[0], position[1],
				position[2], 1.0f);
			const glm::mat3 linear(skin);
			const glm::fvec3 linearNormal = linear * glm::fvec3(normal[0], normal[1], normal[2]);
			const glm::fvec3 linearTangent = linear
				* glm::fvec3(tangent[0], tangent[1], tangent[2]);
			position[0] = skinnedPosition.x;
			position[1] = skinnedPosition.y;
			position[2] = skinnedPosition.z;
			const float length = glm::length(linearNormal);
			const glm::fvec3 unitNormal = length > 1e-8f ? linearNormal / length
				: glm::fvec3(0.0f, 1.0f, 0.0f);
			normal[0] = unitNormal.x;
			normal[1] = unitNormal.y;
			normal[2] = unitNormal.z;
			tangent[0] = linearTangent.x;
			tangent[1] = linearTangent.y;
			tangent[2] = linearTangent.z;
			return;
		}
	}
	const glm::fvec4 worldPosition = world * glm::fvec4(position[0], position[1], position[2],
		1.0f);
	const glm::fvec3 worldNormal = glm::normalize(normalMatrix * glm::fvec3(normal[0], normal[1],
		normal[2]));
	const glm::fvec4 worldTangent(normalMatrix * glm::fvec3(tangent[0], tangent[1], tangent[2]),
		tangent[3]);
	position[0] = worldPosition.x;
	position[1] = worldPosition.y;
	position[2] = worldPosition.z;
	normal[0] = worldNormal.x;
	normal[1] = worldNormal.y;
	normal[2] = worldNormal.z;
	tangent[0] = worldTangent.x;
	tangent[1] = worldTangent.y;
	tangent[2] = worldTangent.z;
	tangent[3] = worldTangent.w;
}

} // namespace

GltfSceneView::GltfSceneView()
	: residency_(cpuRegistry_, &catalog_),
	  pool_(2),
	  // The streamer owns a separate command dispatcher, so its handle allocator must not start at
	  // one: Kaldi has a single handle namespace and the GUI/factory already own the low ids. Keep
	  // the asset texture handles in a reserved high range instead of colliding with the page.
	  gpuStreamer_(cpuRegistry_, 10000)
{
}

bool GltfSceneView::isValid() const noexcept
{
	return context_ != nullptr && target_.isValid() && hdr_ && hdr_->isValid() && pass_.isValid()
		&& (!deferredEnabled_ || (deferredPass_ && deferredPass_->isValid()))
		&& !progress_.failed;
}

std::vector<GltfSceneView::SceneDescription> GltfSceneView::discoverScenes(Elv::Io::System& io,
	const std::string& root)
{
	std::vector<SceneDescription> scenes;
	SceneDescription sponza;
	sponza.name = "Sponza Demo";
	sponza.sponza = true;
	sponza.sources.push_back(SceneSource{ "New Sponza", "/main_sponza/",
		"/main_sponza/NewSponza_Main_glTF_003.gltf",
		{ "/main_sponza/NewSponza_Main_glTF_003.bin" } });
	sponza.sources.push_back(SceneSource{ "Sponza Curtains", "/pkg_a_curtains/",
		"/pkg_a_curtains/NewSponza_Curtains_glTF.gltf",
		{ "/pkg_a_curtains/NewSponza_Curtains_glTF.bin" } });
	scenes.push_back(std::move(sponza));

	// The built-in Water Viewer: no glTF sources at all, just the FFT ocean and the water grid
	// (`GltfSceneView::create` forces the water stage on for it and keeps its own camera).
	SceneDescription waterViewer;
	waterViewer.name = "Water Viewer";
	waterViewer.waterViewer = true;
	scenes.push_back(std::move(waterViewer));

	// The two head demos of docs/ASSET_PIPELINE.md §2.4. Both documents come from the tooling:
	// `/converted/female/female_head.gltf` (7 meshes, 419 unnamed morph targets each on the five
	// that have them, the `.glb`'s own 17.5 s weights clip) and `/converted/male/male_head.gltf`
	// (the MetaHuman head, whose lip-sync comes from `Tools/VoiceAnalyser`'s `.lvis` track and
	// the face's `.lvmap` maps expanded at load time, see `initializeVisemeClips` - the document
	// carries no lip-sync clip of its own). Both are `AssetConverter to-gltf` output: the source
	// `.glb`/`.fbx` embed or bury their textures, while a converted document references the PNGs
	// the converter extracted next to it (the Sandbox's texture path binds file-URI images only).
	SceneDescription dollHead;
	dollHead.name = "Doll Head Demo";
	dollHead.sources.push_back(SceneSource{ "Doll Head", "/converted/female/",
		"/converted/female/female_head.gltf", { "/converted/female/female_head.bin" } });
	scenes.push_back(std::move(dollHead));

	SceneDescription lipSync;
	lipSync.name = "MetaHuman Lip-Sync Demo";
	lipSync.sources.push_back(SceneSource{ "MetaHuman Head", "/converted/male/",
		"/converted/male/male_head.gltf", { "/converted/male/male_head.bin" } });
	lipSync.voice = "/voices/Dorn_Il-Khan/"
					"ElevenLabs_2024-03-24T16 08 11_Dorn Il-Khan_ivc_s45_sb85_se48_b_m2.mp3";
	// The voice line plays once, so the lip-sync clips must not loop.
	lipSync.loopAnimations = false;
	// The visemes are expanded here, at load time, not baked into `.lanim` clips by
	// `AssetConverter expand-visemes`: one `.lvis` track and one map per face mesh.
	lipSync.visemes.push_back(SceneDescription::VisemeSource {
		"/converted/voices/dorn_line_rhubarb.lvis",
		{ "/converted/male/head_rhubarb.lvmap", "/converted/male/teeth_rhubarb.lvmap" } });
	scenes.push_back(std::move(lipSync));

	std::string base = root;
	while (base.size() > 1u && base.back() == '/')
		base.pop_back();
	for (const std::string& name : listDirectory(io, base)) {
		const std::string modelDirectory = base + "/" + name;
		if (!io.isDirectory(modelDirectory.c_str()))
			continue;
		std::string gltfDirectory = modelDirectory + "/glTF";
		if (!io.isDirectory(gltfDirectory.c_str()))
			gltfDirectory = modelDirectory;
		std::string documentName;
		for (const std::string& file : listDirectory(io, gltfDirectory)) {
			if (extensionOf(file) == "gltf") {
				documentName = file;
				break;
			}
		}
		if (documentName.empty())
			continue;
		const std::string directory = gltfDirectory + "/";
		const std::string document = directory + documentName;

		std::vector<std::string> buffers;
		const std::string text = readVirtualText(io, document);
		bool parsed = false;
		if (!text.empty()) {
			try {
				const nlohmann::json documentJson = nlohmann::json::parse(text);
				const auto buffersJson = documentJson.find("buffers");
				if (buffersJson != documentJson.end() && buffersJson->is_array()) {
					for (const nlohmann::json& buffer : *buffersJson) {
						std::string path;
						if (buffer.contains("uri") && buffer["uri"].is_string()) {
							path = resolveRelativeUri(directory, buffer["uri"].get<std::string>());
						}
						buffers.push_back(std::move(path));
					}
					parsed = true;
				}
			} catch (const std::exception&) {
				parsed = false;
			}
		}
		if (!parsed) {
			for (const std::string& file : listDirectory(io, gltfDirectory)) {
				if (extensionOf(file) == "bin") {
					buffers.push_back(directory + file);
					break;
				}
			}
		}
		SceneDescription scene;
		scene.name = name;
		scene.sources.push_back(SceneSource{ name, directory, document, std::move(buffers) });
		scenes.push_back(std::move(scene));
	}

	// The BSP levels the mounted map archive carries, at the end of the list: the format is a
	// demonstration (`Plugins/Bsp/README.md`), never the engine's own map format, so it comes
	// after every glTF scene. `Sandbox/BspScene` draws one.
	const std::string levelRoot = std::string(kBspRoot) + "/maps";
	for (const std::string& file : listDirectory(io, levelRoot)) {
		if (extensionOf(file) != "bsp")
			continue;
		SceneDescription scene;
		scene.name = file.substr(0, file.size() - 4);
		scene.bsp = true;
		scene.bspPath = levelRoot + "/" + file;
		scene.bspRoot = std::string(kBspRoot) + "/";
		scenes.push_back(std::move(scene));
	}

	// Sith-engine `.jkl` 3D sector-portal levels (`Plugins/Jkl`, `Sandbox/JklScene`): inspect
	// only the episode `.gob` directories without loading the archive payloads into RAM.
	const std::vector<std::string> jkResourceArchives {
		"/jk/episode/JK1.GOB",
		"/jk/episode/JK1MP.GOB",
		"/jk/resource/Res2.gob",
		"/jk/resource/Res1hi.gob",
	};
	for (const char* episodeGob : { "/jk/episode/JK1.GOB", "/jk/episode/JK1MP.GOB" }) {
		try {
			Elv::Io::uDevice dev = io.openUnique(episodeGob, Elv::Io::Mode::READ);
			if (!dev || !dev->isValid())
				continue;
			dev->seek(0, Elv::Io::SeekOrigin::END);
			const long end = dev->tell();
			dev->seek(0, Elv::Io::SeekOrigin::SET);
			if (end <= 0)
				continue;
			Lotte::Jkl::GobArchive gob;
			if (!gob.parseDirectory(*dev, static_cast<std::uint64_t>(end)))
				continue;
			std::vector<std::string> jklEntries;
			for (const Lotte::Jkl::GobEntry& entry : gob.entries()) {
				if (extensionOf(entry.path) == "jkl")
					jklEntries.push_back(entry.path);
			}
			std::sort(jklEntries.begin(), jklEntries.end());
			for (const std::string& entryPath : jklEntries) {
				std::string stem = entryPath;
				if (const std::size_t slash = stem.find_last_of('/'); slash != std::string::npos)
					stem.erase(0, slash + 1u);
				if (stem.size() > 4u)
					stem.erase(stem.size() - 4u);
				SceneDescription scene;
				scene.name = "jk_" + stem;
				scene.jkl = true;
				scene.jklArchive = episodeGob;
				scene.jklEntry = entryPath;
				scene.jklResourceArchives = jkResourceArchives;
				scenes.push_back(std::move(scene));
			}
		} catch (const std::exception&) {
		}
	}

	// Build Engine `.MAP` v7 2.5D sector-portal levels (`Plugins/Build`, `Sandbox/BuildScene`)
	// mounted from `DUKE3D.GRP` at `/duke`.
	for (const std::string& file : listDirectory(io, "/duke")) {
		if (extensionOf(file) != "map")
			continue;
		std::string stem = file.substr(0, file.size() - 4u);
		for (char& ch : stem)
			ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
		SceneDescription scene;
		scene.name = "duke_" + stem;
		scene.build = true;
		scene.buildPath = "/duke/" + file;
		scene.buildRoot = "/duke/";
		scenes.push_back(std::move(scene));
	}

	// The Elder Scrolls II: Daggerfall streaming 2D cell-grid world (`Plugins/Daggerfall`,
	// `Sandbox/DaggerfallScene`) when `ARENA2/WOODS.WLD` is mounted at `/daggerfall`.
	if (io.exists("/daggerfall/WOODS.WLD")) {
		SceneDescription scene;
		scene.name = "daggerfall_iliac_bay";
		scene.daggerfall = true;
		scene.daggerfallRoot = "/daggerfall/";
		scenes.push_back(std::move(scene));
	}
	return scenes;
}

void GltfSceneView::onExposureReadback(const void* data, std::uint32_t size,
		std::uint16_t width, std::uint16_t height, std::uint32_t rowPitch, void* userData)
{
	(void)width;
	(void)height;
	(void)rowPitch;
	if (userData == nullptr)
		return;
	*static_cast<Lotte::Gfx::ExposureState*>(userData) =
		Lotte::Gfx::decodeExposureReadback(data, size);
}

std::unique_ptr<GltfSceneView> GltfSceneView::create(Lotte::Gfx::KaldiContext& context,
	Elv::Io::System& io, std::uint16_t width, std::uint16_t height,
	std::uint32_t textureLimit, const SceneDescription& scene,
	Lotte::Gfx::AntialiasMode antialias, bool hashedAlpha, bool taa,
	bool proceduralMaterial, std::uint32_t proceduralSize,
	const Lotte::Procedural::ProceduralMaterialParams& proceduralParams,
	bool proceduralTerrain, bool wboit, bool dof, bool grass, bool water, bool motionBlur, bool probes,
	bool fog, bool instanced, Lotte::Gfx::SsaoVariant ssaoVariant, std::uint8_t wboitLayers,
	Lotte::Gfx::ShadowQualityTier shadowQuality, Lotte::Gfx::ShadowFilterMode shadowFilter,
	std::uint32_t probeBounces, bool lensFlare, bool autoExposure,
	bool hiZOcclusion, bool profileEnabled, bool deferred, bool graphMaterials)
{
	auto view = std::unique_ptr<GltfSceneView>(new GltfSceneView());
	view->deferredEnabled_ = deferred;
	view->graphMaterialsEnabled_ = graphMaterials && !deferred;
	if (view->graphMaterialsEnabled_) {
		Sandbox::log("GraphMaterials: enabled for Core-PBR Early-Z opaque draws");
	}
	view->autoExposure_ = autoExposure;
	view->hiZOcclusion_ = hiZOcclusion;
	view->profileEnabled_ = profileEnabled;
	view->shadowQuality_ = shadowQuality;
	view->shadowFilter_ = shadowFilter;
	view->probeBounces_ = std::min(probeBounces, Lotte::Gfx::ProbeUpdateMaxBounces);
	view->lensFlareEnabled_ = lensFlare;
	view->context_ = &context;
	view->io_ = &io;
	view->textureLimit_ = std::max(64u, textureLimit);
	view->antialias_ = antialias;
	view->hashedAlpha_ = hashedAlpha;
	view->taa_ = taa;
	view->wboit_ = wboit;
	view->wboitLayers_ = static_cast<std::uint8_t>(std::clamp<std::uint32_t>(
		wboitLayers, 1u, Lotte::Material::kWboitMaxLayers));
	view->instanced_ = instanced;
	view->ssaoVariant_ = ssaoVariant;
	view->proceduralMaterial_ = proceduralMaterial || proceduralTerrain;
	view->proceduralTerrain_ = proceduralTerrain;
	view->proceduralSize_ = std::max(16u, proceduralSize);
	view->proceduralParams_ = proceduralParams;
	view->proceduralParams_.recipeAndSize.y = view->proceduralSize_;
	view->proceduralParams_.recipeAndSize.z = view->proceduralSize_;
	if (view->proceduralMaterial_) {
		if (view->proceduralTerrain_) {
			view->terrainPass_ = Lotte::Procedural::TerrainMaterialPass::create(
				context.resources(), view->proceduralSize_, view->proceduralSize_, 4u);
			view->terrainParams_.blendWidth = 0.35f;
			view->terrainParams_.layers = {
				{ Lotte::Procedural::proceduralParamsForSand(3u), 0.35f },
				{ Lotte::Procedural::proceduralParamsForDirt(5u), 0.68f },
				{ Lotte::Procedural::proceduralParamsForSnow(9u), 10.0f } };
			view->terrainElevation_.resize(std::size_t(view->proceduralSize_)
				* view->proceduralSize_);
			for (std::uint32_t y = 0; y < view->proceduralSize_; ++y) {
				for (std::uint32_t x = 0; x < view->proceduralSize_; ++x) {
					const float u = float(x) / float(std::max(1u, view->proceduralSize_ - 1u));
					const float v = float(y) / float(std::max(1u, view->proceduralSize_ - 1u));
					view->terrainElevation_[std::size_t(y) * view->proceduralSize_ + x] =
						0.58f + 0.28f * std::sin(u * 6.2831853f * 1.5f)
						* std::cos(v * 6.2831853f * 1.2f) + 0.10f * std::sin((u + v) * 9.0f);
				}
			}
		} else {
			view->proceduralPass_ = Lotte::Procedural::ProceduralMaterialPass::create(
				context.resources(), view->proceduralSize_, view->proceduralSize_);
		}
		view->proceduralTextures_ = Lotte::Gfx::ProceduralMaterialTextures::create(
			context.resources(), std::uint16_t(view->proceduralSize_),
			std::uint16_t(view->proceduralSize_));
		view->proceduralReady_ = !view->proceduralTerrain_
			? (view->proceduralPass_.isValid() && view->proceduralTextures_.isValid())
			: (view->terrainPass_.isValid() && view->proceduralTextures_.isValid());
		Sandbox::log("Procedural material: %s at %u px%s",
			view->proceduralReady_ ? (view->proceduralTerrain_
				? "terrain compute pack enabled" : "compute pack enabled") : "pass creation failed",
			view->proceduralSize_, view->proceduralReady_ ? "" : " (using scene textures)");
	}
	// The built-in Water Viewer is the water scene: the FFT ocean and the grid without a model.
	if (scene.waterViewer) {
		water = true;
	}
	view->sceneName_ = scene.name.empty() ? std::string("Scene") : scene.name;
	view->sponza_ = scene.sponza;
	view->waterViewer_ = scene.waterViewer;
	view->loopAnimations_ = scene.loopAnimations;
	view->visemeSources_ = scene.visemes;
	if (view->textureLimit_ > 1024u) {
		// 2K+ textures are 4x the decoded bytes. Raise the scene budgets so the quality setting
		// actually loads instead of stopping at the 768 MiB default with a missing-texture frame.
		view->cpuBudget_ = 3072ull << 20;
		view->gpuBudget_ = 1536ull << 20;
	}

	Lotte::Gfx::RenderTargetDescription description;
	description.width = width;
	description.height = height;
	// 10-bit output (opt-in `[Graphics] bTenBitOutput`, honoured by the backend as
	// `HalCapabilities::presentationFormat`): the display target, the chain's LDR stage and the
	// grade's dither step agree on the format, and only when the device both presents ten bits and
	// can store to the format - every post pass writes its destination as a storage image.
	const bool tenBit = context.device() != nullptr
		&& context.device()->capabilities().presentationFormat == Kld::TextureFormat::RGB10A2U
		&& context.device()->capabilities().supportsTenBitStorageImage;
	const Kld::TextureFormat outputFormat =
		tenBit ? Kld::TextureFormat::RGB10A2U : Kld::TextureFormat::RGBA8U;
	description.colorFormat = outputFormat;
	description.depth = false;
	description.sampleable = true;
	description.clearColor = glm::fvec4(0.02f, 0.025f, 0.035f, 1.0f);
	view->target_ = Lotte::Gfx::RenderTarget::create(context.resources(), description);
	if (!view->target_.isValid()) {
		view->fail("the display target could not be created");
		return view;
	}
	Lotte::Gfx::HdrChainDescription hdrDescription;
	hdrDescription.width = width;
	hdrDescription.height = height;
	hdrDescription.outputFormat = outputFormat;
	hdrDescription.antialias = view->antialias_;
	hdrDescription.taa.enabled = view->taa_;
	hdrDescription.aoEnabled = true;
	hdrDescription.aoHalfResolution = true;
	hdrDescription.transmissionEnabled = true;
	hdrDescription.depthHierarchyEnabled = true;
	// `bAutoExposure`: the histogram and adapt passes run over the pre-bloom colour and the
	// grading pass multiplies the derived exposure in; the 1x1 state is read back below.
	hdrDescription.autoExposure.enabled = view->autoExposure_;
	hdrDescription.ao.radius = 180.0f;
	hdrDescription.ao.intensity = 2.5f;
	hdrDescription.ao.bias = view->aoBias_;
	hdrDescription.ao.worldRadius = view->aoWorldRadius_;
	hdrDescription.ao.sampleCount = 16;
	hdrDescription.ao.variant = view->ssaoVariant_;
	hdrDescription.wboitEnabled = wboit && !view->deferredEnabled_;
	hdrDescription.wboitLayers = view->wboitLayers_;
	hdrDescription.outlineEnabled = !view->deferredEnabled_;
	hdrDescription.dofEnabled = dof;
	hdrDescription.motionBlurEnabled = motionBlur;
	if (lensFlare) {
		hdrDescription.lensFlareEnabled = true;
		hdrDescription.lensFlare.intensity = 1.15f;
		hdrDescription.lensFlare.ghostChromaticAberration = 0.08f;
		hdrDescription.lensFlare.streakNoiseStrength = 0.65f;
		hdrDescription.lensFlare.streakNoiseFrequency = 18.0f;
	}
	if (fog) {
		hdrDescription.fog.enabled = true;
		hdrDescription.fog.density = 0.015f;
		hdrDescription.fog.anisotropy = 0.6f;
		hdrDescription.fog.maxDistance = 64.0f;
		hdrDescription.fog.scattering = glm::fvec3(0.7f, 0.8f, 0.9f);
		hdrDescription.fog.lightDirection = glm::fvec3(0.35f, 0.8f, 0.45f);
		hdrDescription.fog.lightColour = glm::fvec3(1.0f, 0.95f, 0.85f);
	}
	view->hdr_ = std::make_unique<Lotte::Gfx::HdrChain>(
		Lotte::Gfx::HdrChain::create(context.resources(), hdrDescription));
	if (!view->hdr_ || !view->hdr_->isValid()) {
		view->fail("the HDR chain could not be created");
		return view;
	}
	view->hiZConsumer_ = std::make_unique<Lotte::Gfx::HiZOcclusionConsumer>(
		Lotte::Gfx::HiZOcclusionConsumer::create(context.resources(), 4096u, 64u, 2u));
	// ACES compresses the highlight shoulder instead of letting the sRGB encode clip it, which is
	// what turned the first HDR-less pass into a nearly uniform white wall. Exposure stays below
	// one so the authored albedo and the lamp falloff still read as contrast rather than haze.
	view->grade_.exposure = 0.9f;
	view->grade_.toneMap = Lotte::Gfx::ToneMap::Aces;
	view->grade_.outputSrgb = true;
	view->grade_.lutEnabled = false;
	view->grade_.grain = 0.02f;
	view->grade_.ditherDepth = tenBit ? Lotte::Gfx::DitherDepth::TenBit
									  : Lotte::Gfx::DitherDepth::EightBit;

	const Lotte::Gfx::VertexLayout layout = sceneLayout();
	const Lotte::Gfx::EmbeddedShader& vertex = Lotte::Gfx::embeddedShader("lambert_morph.vert");
	const Lotte::Gfx::EmbeddedShader& fragment = Lotte::Gfx::embeddedShader("lambert.frag");
	const std::span<const Kld::AttributeDescriptor> attributes = layout.attributes();
	const Lotte::Gfx::Pipeline pipeline(
		{ Lotte::Gfx::ShaderBinary(vertex.stage, vertex.wordSpan()),
		  Lotte::Gfx::ShaderBinary(fragment.stage, fragment.wordSpan()) },
		std::vector<Kld::AttributeDescriptor>(attributes.begin(), attributes.end()),
		layout.stride());
	view->pass_ = Lotte::Gfx::ForwardPass::createMorphed(context.resources(), pipeline);
	if (!view->pass_.isValid()) {
		view->fail("the forward pass could not be created");
		return view;
	}
	{
		const Lotte::Gfx::EmbeddedShader& opaqueFragment =
			Lotte::Gfx::embeddedShader("lambert_opaque.frag");
		const Lotte::Gfx::Pipeline opaquePipeline(
			{ Lotte::Gfx::ShaderBinary(vertex.stage, vertex.wordSpan()),
			  Lotte::Gfx::ShaderBinary(opaqueFragment.stage, opaqueFragment.wordSpan()) },
			std::vector<Kld::AttributeDescriptor>(attributes.begin(), attributes.end()),
			layout.stride());
		view->opaquePass_ =
			Lotte::Gfx::ForwardPass::createMorphed(context.resources(), opaquePipeline);
	}
	{
		const Lotte::Gfx::EmbeddedShader& staticVertex =
			Lotte::Gfx::embeddedShader("lambert.vert");
		const Lotte::Gfx::EmbeddedShader& coreFragment =
			Lotte::Gfx::embeddedShader("lambert_core.frag");
		const Lotte::Gfx::EmbeddedShader& coreOpaqueFragment =
			Lotte::Gfx::embeddedShader("lambert_core_opaque.frag");
		const Lotte::Gfx::Pipeline corePipeline(
			{ Lotte::Gfx::ShaderBinary(staticVertex.stage, staticVertex.wordSpan()),
			  Lotte::Gfx::ShaderBinary(coreFragment.stage, coreFragment.wordSpan()) },
			std::vector<Kld::AttributeDescriptor>(attributes.begin(), attributes.end()),
			layout.stride());
		view->corePass_ = Lotte::Gfx::ForwardPass::create(context.resources(), corePipeline);
		const Lotte::Gfx::Pipeline coreOpaquePipeline(
			{ Lotte::Gfx::ShaderBinary(staticVertex.stage, staticVertex.wordSpan()),
			  Lotte::Gfx::ShaderBinary(coreOpaqueFragment.stage, coreOpaqueFragment.wordSpan()) },
			std::vector<Kld::AttributeDescriptor>(attributes.begin(), attributes.end()),
			layout.stride());
		view->coreOpaquePass_ =
			Lotte::Gfx::ForwardPass::create(context.resources(), coreOpaquePipeline);
	}
	view->installWboitEmit();
	view->installOutlineMask();
	view->createDeferredResources();
	if (view->instanced_) {
		// The instanced sibling (`bInstanced`): the same fragment module over
		// `lambert_instanced.vert.hlsl`, which reads one `InstanceRecord` per `SV_InstanceID`
		// from storage slot 1 of set 3.
		const Lotte::Gfx::EmbeddedShader& instancedVertex =
			Lotte::Gfx::embeddedShader("lambert_instanced.vert");
		const Lotte::Gfx::Pipeline instancedPipeline(
			{ Lotte::Gfx::ShaderBinary(instancedVertex.stage, instancedVertex.wordSpan()),
			  Lotte::Gfx::ShaderBinary(fragment.stage, fragment.wordSpan()) },
			std::vector<Kld::AttributeDescriptor>(attributes.begin(), attributes.end()),
			layout.stride());
		view->instancedPass_ =
			Lotte::Gfx::ForwardPass::createInstanced(context.resources(), instancedPipeline);
		if (!view->instancedPass_.isValid()) {
			view->instanced_ = false;
			Sandbox::log("Instancing: the instanced forward pass could not be created; "
						 "bInstanced is ignored");
		} else {
			const Lotte::Gfx::EmbeddedShader& opaqueFragment =
				Lotte::Gfx::embeddedShader("lambert_opaque.frag");
			const Lotte::Gfx::Pipeline instancedOpaquePipeline(
				{ Lotte::Gfx::ShaderBinary(instancedVertex.stage, instancedVertex.wordSpan()),
				  Lotte::Gfx::ShaderBinary(opaqueFragment.stage, opaqueFragment.wordSpan()) },
				std::vector<Kld::AttributeDescriptor>(attributes.begin(), attributes.end()),
				layout.stride());
			view->instancedOpaquePass_ = Lotte::Gfx::ForwardPass::createInstanced(
				context.resources(), instancedOpaquePipeline);
			const Lotte::Gfx::EmbeddedShader& coreFragment =
				Lotte::Gfx::embeddedShader("lambert_core.frag");
			const Lotte::Gfx::EmbeddedShader& coreOpaqueFragment =
				Lotte::Gfx::embeddedShader("lambert_core_opaque.frag");
			const Lotte::Gfx::Pipeline coreInstancedPipeline(
				{ Lotte::Gfx::ShaderBinary(instancedVertex.stage, instancedVertex.wordSpan()),
				  Lotte::Gfx::ShaderBinary(coreFragment.stage, coreFragment.wordSpan()) },
				std::vector<Kld::AttributeDescriptor>(attributes.begin(), attributes.end()),
				layout.stride());
			view->coreInstancedPass_ = Lotte::Gfx::ForwardPass::createInstanced(
				context.resources(), coreInstancedPipeline);
			const Lotte::Gfx::Pipeline coreInstancedOpaquePipeline(
				{ Lotte::Gfx::ShaderBinary(instancedVertex.stage, instancedVertex.wordSpan()),
				  Lotte::Gfx::ShaderBinary(coreOpaqueFragment.stage, coreOpaqueFragment.wordSpan()) },
				std::vector<Kld::AttributeDescriptor>(attributes.begin(), attributes.end()),
				layout.stride());
			view->coreInstancedOpaquePass_ = Lotte::Gfx::ForwardPass::createInstanced(
				context.resources(), coreInstancedOpaquePipeline);
		}
	}

	Lotte::Gfx::RenderTargetDescription shadowDescription;
	shadowDescription.width = 1024;
	shadowDescription.height = 1024;
	shadowDescription.colorFormat = Kld::TextureFormat::RGBA8U;
	shadowDescription.depth = true;
	shadowDescription.depthFormat = Kld::TextureFormat::DEPTH_COMPONENT24;
	shadowDescription.sampleable = true;
	shadowDescription.clearColor = glm::fvec4(0.0f, 0.0f, 0.0f, 1.0f);
	view->cascadeShadowAtlas_ = Lotte::Gfx::CascadeShadowAtlas::create(context.resources(),
		Lotte::Gfx::shadowTierSettings(view->shadowQuality_).resolution, 3);
	if (!view->cascadeShadowAtlas_.isValid()) {
		view->fail("the cascade shadow atlas could not be created");
		return view;
	}
	Lotte::Gfx::RenderTargetDescription spotShadowDescription = shadowDescription;
	spotShadowDescription.width = static_cast<std::uint16_t>(1024
		* Lotte::Gfx::SpotShadowAtlasColumns);
	spotShadowDescription.height = static_cast<std::uint16_t>(1024
		* Lotte::Gfx::SpotShadowAtlasRows);
	view->spotShadowTarget_ = Lotte::Gfx::RenderTarget::create(context.resources(),
		spotShadowDescription);
	if (!view->spotShadowTarget_.isValid()) {
		view->fail("the spot shadow atlas could not be created");
		return view;
	}
	Lotte::Gfx::RenderTargetDescription pointShadowDescription = shadowDescription;
	pointShadowDescription.width = static_cast<std::uint16_t>(pointShadowFaceSize
		* Lotte::Gfx::PointShadowArrayColumns);
	pointShadowDescription.height = static_cast<std::uint16_t>(pointShadowFaceSize
		* Lotte::Gfx::PointShadowArrayRows);
	view->pointShadowAtlas_ = Lotte::Gfx::RenderTarget::create(context.resources(),
		pointShadowDescription);
	if (!view->pointShadowAtlas_.isValid()) {
		view->fail("the point shadow atlas could not be created");
		return view;
	}
	view->clusterMap_ = Lotte::Gfx::WriteableTexture2D::create(context.resources(), 16, 8 * 24);
	if (!view->clusterMap_.isValid()) {
		view->fail("the cluster light map could not be created");
		return view;
	}
	view->clusterPass_ = Lotte::Gfx::ClusterPass::create(context.resources());
	if (!view->clusterPass_.isValid()) {
		view->fail("the cluster compute pipeline could not be created");
		return view;
	}
	const Lotte::Gfx::EmbeddedShader& shadowVertex =
		Lotte::Gfx::embeddedShader("shadow_morph.vert");
	const Lotte::Gfx::EmbeddedShader& shadowFragment = Lotte::Gfx::embeddedShader("shadow.frag");
	const Lotte::Gfx::Pipeline shadowPipeline(
		{ Lotte::Gfx::ShaderBinary(shadowVertex.stage, shadowVertex.wordSpan()),
		  Lotte::Gfx::ShaderBinary(shadowFragment.stage, shadowFragment.wordSpan()) },
		std::vector<Kld::AttributeDescriptor>(attributes.begin(), attributes.end()),
		layout.stride());
	view->shadowPass_ = Lotte::Gfx::ShadowPass::createMorphed(context.resources(),
		shadowPipeline);
	if (!view->shadowPass_.isValid()) {
		view->fail("the shadow pass could not be created");
		return view;
	}
	{
		const Lotte::Gfx::EmbeddedShader& staticShadowVertex =
			Lotte::Gfx::embeddedShader("shadow.vert");
		const Lotte::Gfx::Pipeline staticShadowPipeline(
			{ Lotte::Gfx::ShaderBinary(staticShadowVertex.stage, staticShadowVertex.wordSpan()),
			  Lotte::Gfx::ShaderBinary(shadowFragment.stage, shadowFragment.wordSpan()) },
			std::vector<Kld::AttributeDescriptor>(attributes.begin(), attributes.end()),
			layout.stride());
		view->staticShadowPass_ = Lotte::Gfx::ShadowPass::create(context.resources(),
			staticShadowPipeline);
		MeshData clearData(layout);
		const float positions[3][3] {
			{ -1.0f, -1.0f, 1.0f },
			{  3.0f, -1.0f, 1.0f },
			{ -1.0f,  3.0f, 1.0f },
		};
		const float normal[3] { 0.0f, 0.0f, 1.0f };
		clearData.openSubmesh(0u);
		for (int i = 0; i < 3; ++i) {
			const std::uint32_t idx = clearData.pushVertex();
			clearData.setVertexChannel(idx, VertexChannel::Position,
				std::span<const float>(positions[i], 3));
			clearData.setVertexChannel(idx, VertexChannel::Normal,
				std::span<const float>(normal, 3));
			clearData.pushIndex(idx);
		}
		clearData.closeSubmesh();
		view->depthClearData_.emplace(std::move(clearData));
		view->depthClearMesh_ = std::make_unique<Lotte::Gfx::UploadedMesh>(
			Lotte::Gfx::uploadMesh(context.resources().commands(), *view->depthClearData_));
		view->depthClearRange_ = Lotte::Gfx::MeshDrawRange { 0u, 3u, 0, 1u };
	}
	if (view->instanced_) {
		// The instanced shadow sibling (`bInstanced`): the same fragment module over
		// `shadow_instanced.vert.hlsl`, which reads one `InstanceRecord` per `SV_InstanceID`
		// from storage slot 1 of set 3 (`instance_common.hlsl`, shared with the forward stage).
		const Lotte::Gfx::EmbeddedShader& instancedShadowVertex =
			Lotte::Gfx::embeddedShader("shadow_instanced.vert");
		const Lotte::Gfx::Pipeline instancedShadowPipeline(
			{ Lotte::Gfx::ShaderBinary(instancedShadowVertex.stage,
				instancedShadowVertex.wordSpan()),
			  Lotte::Gfx::ShaderBinary(shadowFragment.stage, shadowFragment.wordSpan()) },
			std::vector<Kld::AttributeDescriptor>(attributes.begin(), attributes.end()),
			layout.stride());
		view->instancedShadowPass_ = Lotte::Gfx::ShadowPass::createInstanced(
			context.resources(), instancedShadowPipeline);
		if (!view->instancedShadowPass_.isValid()) {
			Sandbox::log("Instancing: the instanced shadow pass could not be created; "
					 "instanced casters draw one shadow");
		}
	}
	if (grass) {
		Lotte::Gfx::GrassFieldSettings grassSettings;
		grassSettings.dimension = 64u;
		grassSettings.cellSize = 0.25f;
		grassSettings.chunkSize = 4.0f;
		grassSettings.lodDistance = 20.0f;
		grassSettings.cullDistance = 60.0f;
		view->grassSettings_ = grassSettings;
		const bool conformingTerrain = view->proceduralTerrain_
			&& view->terrainElevation_.size()
				== std::size_t(view->proceduralSize_) * view->proceduralSize_;
		std::vector<Lotte::Gfx::GrassInstance> instances = conformingTerrain
			? Lotte::Gfx::initialiseGrassField(grassSettings, view->terrainElevation_,
				view->proceduralSize_, view->proceduralSize_)
			: Lotte::Gfx::initialiseGrassField(grassSettings,
				[](float, float) { return 0.0f; });
		view->grassChunks_ = Lotte::Gfx::buildGrassChunks(instances, grassSettings);
		view->grassScatter_ = Lotte::Gfx::GrassScatterPass::create(context.resources(), 4096u);
		view->grassDraw_ = Lotte::Gfx::GrassDraw::create(context.resources(), 4096u, 64u);
		view->grassBladeData_.emplace(Lotte::Gfx::grassBladeMesh(3u));
		view->grassQuadData_.emplace(Lotte::Gfx::grassQuadMesh());
		view->grassBladeMesh_ = std::make_unique<Lotte::Gfx::UploadedMesh>(
			Lotte::Gfx::uploadMesh(context.resources().commands(), *view->grassBladeData_));
		view->grassQuadMesh_ = std::make_unique<Lotte::Gfx::UploadedMesh>(
			Lotte::Gfx::uploadMesh(context.resources().commands(), *view->grassQuadData_));
		view->grassBladeRanges_ = Lotte::Gfx::drawRangesOf(*view->grassBladeData_);
		view->grassQuadRanges_ = Lotte::Gfx::drawRangesOf(*view->grassQuadData_);
		Kld::HandleId grassHeight = 0;
		if (conformingTerrain) {
			view->terrainHeightTexture_.emplace(context.resources().createTexture2D(
				Kld::TextureFormat::R32F,
				static_cast<std::uint16_t>(view->proceduralSize_),
				static_cast<std::uint16_t>(view->proceduralSize_),
				view->terrainElevation_.data()));
			grassHeight = view->terrainHeightTexture_->id();
		}
		view->grassScatter_.record(grassSettings, grassHeight);
		view->grassEnabled_ = view->grassScatter_.isValid() && view->grassDraw_.isValid()
			&& view->grassBladeMesh_->isValid() && view->grassQuadMesh_->isValid()
			&& !view->grassChunks_.empty() && !view->grassBladeRanges_.empty()
			&& !view->grassQuadRanges_.empty();
		if (!view->grassEnabled_)
			Sandbox::log("Grass: the field could not be created; bGrass is ignored");
	}
	if (water) {
		view->oceanPass_ = Lotte::Gfx::OceanFftPass::create(context.resources(), 64u, 4u);
		view->waterPass_ = Lotte::Gfx::WaterPass::create(context.resources());
		view->reflectionPass_ = Lotte::Gfx::ScreenSpaceReflectionPass::create(
			context.resources(), context.resources().conventions());
		Lotte::Gfx::RenderTargetDescription reflection;
		reflection.width = width;
		reflection.height = height;
		reflection.colorFormat = Kld::TextureFormat::RGBA16F;
		reflection.depth = false;
		reflection.sampleable = true;
		view->reflectionTarget_.emplace(
			Lotte::Gfx::RenderTarget::create(context.resources(), reflection));
		// The water surface prepass target: the encoded meso normal in the colour attachment and
		// the surface depth in the depth attachment, so `ScreenSpaceReflectionPass` can march
		// from the water pixels against the opaque scene (`WaterPass::recordSurface`).
		Lotte::Gfx::RenderTargetDescription reflectionSurface;
		reflectionSurface.width = width;
		reflectionSurface.height = height;
		reflectionSurface.colorFormat = Kld::TextureFormat::RGBA16F;
		reflectionSurface.depth = true;
		reflectionSurface.sampleable = true;
		reflectionSurface.storage = false;
		view->reflectionSurface_.emplace(
			Lotte::Gfx::RenderTarget::create(context.resources(), reflectionSurface));
		view->waterGridData_.emplace(Lotte::Gfx::waterGridMesh(64u, 100.0f));
		view->waterGridMesh_ = std::make_unique<Lotte::Gfx::UploadedMesh>(
			Lotte::Gfx::uploadMesh(context.resources().commands(), *view->waterGridData_));
		view->waterGridRanges_ = Lotte::Gfx::drawRangesOf(*view->waterGridData_);
		view->oceanSettings_.size = 64u;
		view->oceanSettings_.cascades = 4u;
		view->oceanSettings_.patchSize = 100.0f;
		// One wind sea partitioned across the four cascades: a steep short chop (`alpha` 0.0162
		// in the JONSWAP sense, peaks 2.6x each cascade's lowest band frequency so the dominant
		// wave of cascade 0 is ~10 units long instead of the 96-unit swell of the default
		// spectrum, and a short-wave fade of 0.9 / k_nyquist so the band tapers toward the grid's
		// finest wavenumber). The defaults are a 0.0081 gale swell with peak omega 0.8: shared by
		// all four cascades it put a ~5-unit, 96-unit-long swell on every layer at once, which
		// sampled on the 1.56-unit vertex lattice aliased into slowly rotating stretched triangles
		// and collected foam where the Jacobian folded.
		Lotte::Gfx::OceanWindSea sea;
		sea.alpha = 0.0162f;
		sea.peakFactor = 2.6f;
		sea.shortWavesFade = 0.9f;
		sea.windDirection = 0.6f;
		view->oceanSettings_.spectrum = Lotte::Gfx::oceanCascadeSpectra(view->oceanSettings_, sea);
		// Foam from the Jacobian. `foamBias` - `foamThreshold` is the Jacobian below which a texel
		// foams (`ocean_assemble.comp`: `biased = max(0, foamBias - jacobian)` gated by
		// `biased > foamThreshold`). The reference scene uses 0.85 / 0, but its sea is far
		// gentler: on this alpha 0.0162 chop 35 % of texels dip below 0.85 in cascades 0 and 1,
		// the per-cascade equilibrium `foamAdd * biased / (1 - exp(-foamDecay))` saturates, and
		// the water turns solid foam colour within ~2 s. At 0.55 / 0.05 only Jacobians below 0.5
		// foam (~5 % of texels), so the whitecrests stay crests. `foamAdd` and `foamDecay` are the
		// reference's (`SampleScene.unity`: 0.1, 0.0175), per frame like the reference.
		// Diffusion 0: the reference leaves `CS_AccumulateFoam` a stub, so its foam stays the
		// crisp Jacobian field; a per-frame 4-neighbour blur turned it into soft blobs.
		view->oceanSettings_.foamBias = 0.55f;
		view->oceanSettings_.foamThreshold = 0.05f;
		view->oceanSettings_.foamAdd = 0.1f;
		view->oceanSettings_.foamDecay = 0.0175f;
		view->oceanSettings_.foamDiffusion = 0.0f;
		view->waterEnabled_ = view->oceanPass_.isValid() && view->waterPass_.isValid()
			&& view->waterGridMesh_->isValid() && !view->waterGridRanges_.empty();
		if (!view->waterEnabled_)
			Sandbox::log("Water: the ocean pass could not be created; bWater is ignored");
	}
	if (probes) {
		// A fixed world-space grid; each probe is filled from the scene's punctual lights plus
		// `uProbeBounces` diffuse neighbour bounces, and `lambert.frag.hlsl` samples the buffer
		// trilinearly through `FrameUniforms::probeBoundsMin/Max/Counts` at storage slot 5.
		Lotte::Material::IrradianceProbeGrid grid(view->probeBoundsMin_, view->probeBoundsMax_,
			view->probeCounts_);
		Lotte::Gfx::ProbeBudget probeBudget;
		probeBudget.maxProbes = std::max<std::uint32_t>(256u,
			view->probeCounts_.x * view->probeCounts_.y * view->probeCounts_.z);
		probeBudget.maxBounces = Lotte::Gfx::ProbeUpdateMaxBounces;
		view->probePass_.emplace(Lotte::Gfx::ProbeUpdatePass::create(context.resources(), grid,
			probeBudget));
		view->probesEnabled_ = view->probePass_->isValid();
		if (view->probesEnabled_) {
			view->configureForwardPasses([&view](Lotte::Gfx::ForwardPass& pass) {
				pass.setProbeBuffer(view->probePass_->probeBuffer(),
					view->probePass_->probeBufferBytes());
			});
		} else {
			view->probePass_.reset();
			Sandbox::log("Probes: the probe update pass could not be created; bProbes is ignored");
		}
	}
	view->skybox_ = Lotte::Gfx::SkyboxPass::create(context.resources(),
		context.resources().conventions());
	view->buildFrameGraph();

	view->camera_ = std::make_unique<SceneCamera>();
	if (view->sponza_) {
		view->camera_->position = glm::fvec3(-8.80743f, 1.592219f, -0.858258f);
		view->camera_->fovY = 1.021226f;
		view->camera_->yaw = 1.7574f;
		view->camera_->pitch = 0.1956f;
	}
	if (view->waterViewer_) {
		// Float above the surface and look across the 100-unit grid, towards the sky's sun (the
		// bright blob of the sky cube sits almost due +X, 14.6 degrees up); `frameScene` keeps
		// this camera (there are no bounds to frame) and the branches below give the viewer its sun.
		view->camera_->position = glm::fvec3(-12.0f, 3.0f, 8.0f);
		view->camera_->yaw = 1.45f;
		view->camera_->pitch = -0.14f;
		view->camera_->fovY = 0.95f;
	}
	// Sky-to-floor fallback sun: the glTF SUN node has intensity zero, so it must not overwrite
	// this fallback, and its stored rotation corresponds to roughly this high sky direction once
	// converted from glTF's emission convention to "towards the light".
	view->frame_.lightDirection = glm::normalize(glm::fvec4(-0.55f, 0.83f, -0.11f, 0.0f));
	// Direct sun is held far above the sky term so the courtyard pool and upper arches stay
	// readable instead of being flattened by IBL; ACES compresses the highlights at `exposure 0.9`.
	// `ambient.w` (0.85) lets the main-light visibility darken the sky term in roof-shadowed
	// aisles and arch recesses while the sunlit patches keep theirs.
	view->frame_.lightColour = glm::fvec4(13.75f, 13.2f, 12.1f, 0.0f);
	view->frame_.ambient = glm::fvec4(0.04f, 0.05f, 0.07f, 0.85f);
	view->frame_.fogParameters = glm::fvec4(0.68f, 0.73f, 0.82f, 0.0035f);
	view->frame_.shadowParameters = glm::fvec4(0.0f);
	if (!view->sponza_) {
		// The Sample Assets are isolated, usually white-ish PBR objects, not a dark stone
		// interior: a moderate sun against a full-strength sky keeps their materials readable
		// without the Sponza-only exposure and shadowed-ambient balance.
		view->frame_.lightDirection = glm::normalize(glm::fvec4(-0.45f, 0.80f, -0.35f, 0.0f));
		view->frame_.lightColour = glm::fvec4(3.2f, 3.1f, 2.9f, 0.0f);
		view->frame_.ambient = glm::fvec4(0.05f, 0.06f, 0.08f, 0.0f);
		view->frame_.fogParameters = glm::fvec4(0.68f, 0.73f, 0.82f, 0.0f);
		view->environmentIntensity_ = 0.65f;
		view->grade_.exposure = 1.0f;
	}
	if (view->waterViewer_) {
		// An open sea under the sunset sky: the sun is the cube's own bright blob (the white spot on
		// the +X face, 14.6 degrees up), so the GGX lobe's glitter path and the sky reflection's sun
		// line up into one path. A light in a different direction than the sky's sun made the blob's
		// reflection show up as stray white discs on whatever wave face happened to mirror it. The
		// sky cube is LDR, so the environment is taken at full strength here
		// (`environmentIntensity_` 1) rather than the 0.65 the lit Sample Assets use.
		view->frame_.lightDirection = glm::normalize(glm::fvec4(0.9679f, 0.2515f, 0.0246f, 0.0f));
		view->frame_.lightColour = glm::fvec4(3.4f, 2.9f, 2.2f, 0.0f);
		view->environmentIntensity_ = 1.0f;
	}

	view->residency_.setBudget(Euph::Asset::BudgetKind::CpuBytes, view->cpuBudget_);
	view->residency_.setBudget(Euph::Asset::BudgetKind::IoInflightBytes, 512ull << 20);
	view->residency_.setBudget(Euph::Asset::BudgetKind::DecodeInflightBytes, 512ull << 20);
	view->gpuStreamer_.setBudget(view->gpuBudget_);

	// The source paths are the ones `main.cpp` mounts. Keeping them here rather than in the
	// windowing layer makes the scene self-describing and keeps the shell unaware of PhysFS.
	for (const SceneSource& source : scene.sources) {
		view->addSource(source.label, source.directory, source.document, source.buffers);
	}

	Euph::Asset::StreamingSchedulerOptions options;
	options.maxIoJobs = 2;
	options.autoRequestDependencies = true;
	options.residency = &view->residency_;
	options.evictOnBudgetPressure = true;
	options.maxQueuedRequests = 512;

	Elv::Io::System* filesystem = &io;
	Euph::Asset::StreamingScheduler::Loader loader =
		[filesystem](const Euph::Asset::AssetRecord& record) {
			return filesystem->openShared(record.path.c_str(), Elv::Io::Mode::READ);
		};
	const std::uint32_t textureLimitValue = view->textureLimit_;
	Euph::Asset::StreamingScheduler::Decoder decoder =
		[textureLimitValue](const Euph::Asset::AssetRecord& record, std::span<const std::byte> bytes) {
			Euph::Asset::DecodedAsset decoded;
			if (record.type == "gltf" || record.type == "bin") {
				std::vector<std::byte> copy(bytes.begin(), bytes.end());
				decoded.payload = Euph::Asset::makeBytePayload(std::move(copy), "bytes");
				decoded.cpuBytes = bytes.size();
				return decoded;
			}
			const std::string format = extensionOf(record.path);
			const Lotte::Gfx::Rgba8Image full = Lotte::Gfx::decodeImagePayload(bytes, format);
			const Lotte::Gfx::Rgba8Image bounded = downsample(full, textureLimitValue);
			auto target = std::make_shared<Euph::Media::Image::DecodeTarget>(
				Euph::Media::Image::fromImageToDecodeTarget(bounded));
			decoded.payload = Lotte::Asset::makeDecodeTargetPayload(target);
			decoded.cpuBytes = target->getFrames().front().data.size();
			decoded.kind = Euph::Asset::ResourceKind::Image;
			return decoded;
		};

	view->scheduler_ = std::make_unique<Euph::Asset::StreamingScheduler>(
		view->catalog_, view->cpuRegistry_, view->pool_, std::move(loader), std::move(decoder),
		options);
	view->scheduler_->setProgressCallback([pointer = view.get()](const Euph::Asset::StreamProgress& progress) {
		pointer->lastCpuProgress_ = progress;
	});
	view->gpuStreamer_.setProgressCallback([pointer = view.get()](const Lotte::Asset::GpuStreamProgress& progress) {
		pointer->lastGpuProgress_ = progress;
	});

	view->requestSources();
	view->updateProgress();
	view->loadSkybox();
	// The target and the pass record create commands; submit them before the first load poll.
	const Kld::HalStatus status = context.submit();
	if (!status.ok()) {
		view->fail(std::string("graphics submission failed: ")
			+ (status.message != nullptr ? status.message : "no message"));
	}
	return view;
}


struct GltfSceneView::Source {
	struct PointerAnimation {
		std::uint32_t material = 0;
		std::uint32_t inputAccessor = Lotte::Material::NoIndex;
		std::uint32_t outputAccessor = Lotte::Material::NoIndex;
		Lotte::Asset::GltfAnimationInterpolation interpolation
			= Lotte::Asset::GltfAnimationInterpolation::Linear;
	};
	std::string label;
	std::string directory;
	std::string documentPath;
	/// @brief One entry per glTF buffer; empty path/id means an embedded or data-URI buffer.
	std::vector<std::string> binaryPaths;
	std::vector<Euph::Asset::AssetId> binaryIds;
	Euph::Asset::AssetId documentId = 0;
	Lotte::Asset::GltfAsset asset;
	std::vector<PointerAnimation> pointerAnimations;
	std::vector<std::size_t> materialDraws;
	bool parsed = false;
};

struct GltfSceneView::TextureRecord {
	Euph::Asset::AssetId id = 0;
	std::string path;
	bool gpuRequested = false;
	bool failed = false;
};

struct GltfSceneView::DrawItem {
	Lotte::Gfx::MeshDrawRange range;
	Elv::Util::Aabb bounds;
	std::uint32_t primitive = 0;
	/// @brief First vertex of this primitive inside the material draw's combined mesh.
	std::uint32_t vertexBase = 0;
	/// @brief glTF mesh name; a viseme map's `face` names the mesh it drives.
	std::string meshName;
	/// @brief CPU morph targets for this primitive, or empty for a plain item.
	std::shared_ptr<Lotte::Gfx::MorphTargetSet> morphTargets;
	/// @brief GPU copy of @ref morphTargets, uploaded with the geometry.
	std::unique_ptr<Lotte::Gfx::UploadedMorphTargets> uploadedMorph;
	/// @brief Scene node targeted by `MorphWeights` animation tracks.
	std::shared_ptr<Lotte::Scene::SceneMorphNode> morphNode;
	/// @brief Initial weights restored before each animation clip is applied.
	std::vector<float> baseMorphWeights;
	/// @brief `EXT_mesh_gpu_instancing` records in world space, empty for a plain item.
	std::vector<Lotte::Gfx::InstanceRecord> instanceRecords;
	/// @brief The GPU copy of @ref instanceRecords, uploaded with the geometry.
	Lotte::Gfx::InstanceBuffer instances;
};

struct GltfSceneView::MaterialTextures {
	Euph::Asset::AssetId baseColour = 0;
	Euph::Asset::AssetId metallicRoughness = 0;
	Euph::Asset::AssetId normal = 0;
	Euph::Asset::AssetId occlusion = 0;
	Euph::Asset::AssetId emissive = 0;
	Euph::Asset::AssetId clearcoat = 0;
	Euph::Asset::AssetId clearcoatRoughness = 0;
	Euph::Asset::AssetId clearcoatNormal = 0;
	Euph::Asset::AssetId sheenColour = 0;
	Euph::Asset::AssetId sheenRoughness = 0;
	Euph::Asset::AssetId transmission = 0;
	Euph::Asset::AssetId thickness = 0;
	Euph::Asset::AssetId iridescence = 0;
	Euph::Asset::AssetId iridescenceThickness = 0;
	Euph::Asset::AssetId anisotropy = 0;
	Euph::Asset::AssetId specular = 0;
	Euph::Asset::AssetId specularColour = 0;
	Euph::Asset::AssetId multiscatterColour = 0;
	Euph::Asset::AssetId heightMap = 0;
};

struct GltfSceneView::MaterialDraw {
	std::string name;
	std::unique_ptr<MeshData> mesh;
	std::unique_ptr<Lotte::Gfx::UploadedMesh> uploaded;
	Lotte::Material::SurfaceConstants surface;
	Lotte::Gfx::MaterialSurfaceUniforms materialSurface;
	glm::fvec4 baseColour { 1.0f, 1.0f, 1.0f, 1.0f };
	Lotte::Material::RenderState state;
	MaterialTextures textures;
	/// @brief Per-binding sampler descriptions resolved at material build time.
	Lotte::Gfx::MaterialSamplerDescriptions samplers;
	std::vector<DrawItem> items;
	bool drawable = true;
	/// @brief True when the forward draw belongs in the transmissive-surface G-buffer.
	bool transmissive = false;
	std::uint64_t geometryBytes = 0;
};

struct GltfSceneView::BuildUnit {
	std::size_t source = 0;
	std::size_t draw = 0;
	std::uint32_t mesh = 0;
	std::uint32_t primitive = 0;
	glm::mat4 world { 1.0f };
	std::uint32_t node = 0;
	std::uint32_t vertexStart = 0;
	std::uint32_t vertexCount = 0;
	/// @brief Index into @ref skins_ (the glTF skin that binds this primitive), or `NoIndex`.
	std::uint32_t skin = Lotte::Material::NoIndex;
	/// @brief The palette revision the baked vertices were deformed with.
	std::uint64_t skinRevision = 0;
};

/// @brief One glTF skin bound to the scene nodes its joints animate.
struct GltfSceneView::SkinRuntime {
	std::size_t sourceIndex = 0;
	std::uint32_t skinIndex = 0;
	/// @brief Composes `jointWorld * inverseBind` for the skin's joints every update.
	std::shared_ptr<Lotte::Scene::SceneSkinNode> node;
};

struct GltfSceneView::MaterialAnimationRuntime {
	std::size_t draw = std::numeric_limits<std::size_t>::max();
	std::vector<float> times;
	std::vector<glm::vec4> values;
	float duration = 0.0f;
	float time = 0.0f;
};

GltfSceneView::~GltfSceneView()
{
	if (context_ == nullptr || context_->device() == nullptr)
		return;
	// The streamer's handles live in a reserved high range and are owned by a private dispatcher,
	// so they do not disappear with the view. Destroy them explicitly before the next scene creates
	// its own streamer with the same handle range; another scene would otherwise collide with the
	// still-live Kaldi texture handles and fail every upload.
	gpuStreamer_.requestDestroyAll();
	Lotte::Asset::GpuCommandBatch batch = gpuStreamer_.recordEvictions();
	if (batch.empty())
		return;
	batch.commands->getCommandBuffer().swapBuffers();
	const Kld::HalStatus status = batch.commands->submit(*context_->device());
	if (status.ok())
		gpuStreamer_.commitEvictions(batch);
}

void GltfSceneView::requestSources()
{
	for (const Source& source : sources_) {
		scheduler_->request(source.documentId, Euph::Asset::StreamPriority { 10 });
		for (Euph::Asset::AssetId binaryId : source.binaryIds) {
			if (binaryId != 0)
				scheduler_->request(binaryId, Euph::Asset::StreamPriority { 10 });
		}
	}
}

void GltfSceneView::fail(std::string message)
{
	phase_ = Phase::Failed;
	error_ = std::move(message);
	progress_.failed = true;
	progress_.ready = false;
	progress_.stage = "Loading failed";
	progress_.detail = error_;
}

void GltfSceneView::addSource(const std::string& label, const std::string& directory,
	const std::string& document, const std::vector<std::string>& buffers)
{
	Source source;
	source.label = label;
	source.directory = directory;
	source.documentPath = document;
	source.documentId = nextAssetId_++;

	Euph::Asset::AssetRecord documentRecord;
	documentRecord.id = source.documentId;
	documentRecord.path = document;
	documentRecord.type = "gltf";
	catalog_.addRecord(std::move(documentRecord));

	source.binaryPaths = buffers;
	source.binaryIds.resize(buffers.size(), 0);
	for (std::size_t index = 0; index < buffers.size(); ++index) {
		if (buffers[index].empty())
			continue;
		const Euph::Asset::AssetId id = nextAssetId_++;
		source.binaryIds[index] = id;
		Euph::Asset::AssetRecord binaryRecord;
		binaryRecord.id = id;
		binaryRecord.path = buffers[index];
		binaryRecord.type = "bin";
		catalog_.addRecord(std::move(binaryRecord));
	}

	sources_.push_back(std::move(source));
}

std::string GltfSceneView::resolveImagePath(const Source& source, const std::string& uri) const
{
	if (uri.empty())
		return {};
	if (uri.rfind("data:", 0) == 0 || uri.rfind("http:", 0) == 0
		|| uri.rfind("https:", 0) == 0) {
		return {};
	}
	std::string path = uri;
	if (!path.empty() && path.front() == '/')
		return path;
	while (path.rfind("./", 0) == 0)
		path.erase(0, 2);
	std::string directory = source.directory;
	if (!directory.empty() && directory.back() != '/')
		directory.push_back('/');
	return directory + path;
}

Euph::Asset::AssetId GltfSceneView::textureForMaterial(const Source& source,
	std::uint32_t materialIndex, Lotte::Material::TextureSlot slot)
{
	if (materialIndex >= source.asset.materials.size())
		return 0;
	const Lotte::Material::MaterialDescription& material = source.asset.materials[materialIndex];
	const Lotte::Material::TextureBinding& binding = Lotte::Material::textureAt(material, slot);
	if (!binding.isBound() || binding.texture >= source.asset.textures.size())
		return 0;
	const Lotte::Asset::GltfTexture& texture = source.asset.textures[binding.texture];
	if (texture.image == Lotte::Material::NoIndex || texture.image >= source.asset.images.size())
		return 0;
	const Lotte::Asset::GltfImage& image = source.asset.images[texture.image];
	if (image.source != Lotte::Asset::GltfImageSource::File)
		return 0;
	const std::string path = resolveImagePath(source, image.uri);
	if (path.empty())
		return 0;
	const auto existing = textureByPath_.find(path);
	if (existing != textureByPath_.end())
		return existing->second;

	const Euph::Asset::AssetId id = nextAssetId_++;
	Euph::Asset::AssetRecord record;
	record.id = id;
	record.path = path;
	record.type = "image";
	if (!catalog_.addRecord(std::move(record))) {
		--nextAssetId_;
		return 0;
	}
	textureByPath_.emplace(path, id);
	textureIndex_.emplace(id, textures_.size());
	textures_.push_back(TextureRecord{ id, path, false, false });
	return id;
}



void GltfSceneView::parseSources()
{
	for (Source& source : sources_) {
		const Euph::Asset::ResidencyState documentState = cpuRegistry_.state(source.documentId);
		if (documentState == Euph::Asset::ResidencyState::Failed) {
			fail(source.label + ": a source file failed to load");
			return;
		}
		if (documentState != Euph::Asset::ResidencyState::Resident) {
			fail(source.label + ": source files are not resident");
			return;
		}
		for (Euph::Asset::AssetId binaryId : source.binaryIds) {
			if (binaryId == 0)
				continue;
			const Euph::Asset::ResidencyState binaryState = cpuRegistry_.state(binaryId);
			if (binaryState == Euph::Asset::ResidencyState::Failed) {
				fail(source.label + ": a source file failed to load");
				return;
			}
			if (binaryState != Euph::Asset::ResidencyState::Resident) {
				fail(source.label + ": source files are not resident");
				return;
			}
		}

		const Euph::Asset::ResidentPayload* documentPayload =
			cpuRegistry_.payload(source.documentId);
		if (!documentPayload || !documentPayload->data) {
			fail(source.label + ": a retained source payload disappeared");
			return;
		}
		const auto documentBytes =
			std::static_pointer_cast<std::vector<std::byte>>(documentPayload->data);
		if (!documentBytes) {
			fail(source.label + ": the document is not a byte payload");
			return;
		}

		Lotte::Asset::GltfImportResult imported = Lotte::Asset::importGltf(
			std::span<const std::byte>(documentBytes->data(), documentBytes->size()), source.label);
		if (!imported.ok()) {
			fail(source.label + ": glTF import failed: " + imported.message);
			return;
		}
		source.asset = std::move(imported.asset);

		// `KHR_animation_pointer` is not parsed by fastgltf's channel table, so the material
		// base-colour pointer used by AnimatedColorsCube is read from the JSON text here.
		source.pointerAnimations.clear();
		try {
			const std::string text(reinterpret_cast<const char*>(documentBytes->data()),
				documentBytes->size());
			const nlohmann::json document = nlohmann::json::parse(text);
			const auto anims = document.find("animations");
			if (anims != document.end() && anims->is_array()) {
				for (const nlohmann::json& animation : *anims) {
					const auto channels = animation.find("channels");
					const auto samplers = animation.find("samplers");
					if (channels == animation.end() || samplers == animation.end()
						|| !channels->is_array() || !samplers->is_array())
						continue;
					for (const nlohmann::json& channel : *channels) {
						const auto target = channel.find("target");
						if (target == channel.end() || !target->is_object())
							continue;
						if (target->value("path", std::string()) != "pointer")
							continue;
						const auto extensions = target->find("extensions");
						if (extensions == target->end() || !extensions->is_object())
							continue;
						const auto pointerExt = extensions->find("KHR_animation_pointer");
						if (pointerExt == extensions->end() || !pointerExt->is_object())
							continue;
						const std::string pointer = pointerExt->value("pointer", std::string());
						const std::string prefix = "/materials/";
						if (pointer.rfind(prefix, 0) != 0)
							continue;
						const std::size_t slash = pointer.find('/', prefix.size());
						if (slash == std::string::npos)
							continue;
						std::uint32_t material = 0;
						try {
							material = static_cast<std::uint32_t>(
								std::stoul(pointer.substr(prefix.size(), slash - prefix.size())));
						} catch (const std::exception&) {
							continue;
						}
						if (pointer.substr(slash) != "/pbrMetallicRoughness/baseColorFactor")
							continue;
						const std::size_t samplerIndex = channel.value("sampler",
							std::numeric_limits<std::size_t>::max());
						if (samplerIndex >= samplers->size())
							continue;
						const nlohmann::json& sampler = (*samplers)[samplerIndex];
						Source::PointerAnimation converted;
						converted.material = material;
						converted.inputAccessor = sampler.value("input", Lotte::Material::NoIndex);
						converted.outputAccessor = sampler.value("output", Lotte::Material::NoIndex);
						const std::string interpolation = sampler.value("interpolation",
							std::string("LINEAR"));
						if (interpolation == "STEP")
							converted.interpolation
								= Lotte::Asset::GltfAnimationInterpolation::Step;
						else if (interpolation == "CUBICSPLINE")
							converted.interpolation
								= Lotte::Asset::GltfAnimationInterpolation::CubicSpline;
						source.pointerAnimations.push_back(converted);
					}
				}
			}
		} catch (const std::exception&) {
			// GLB binaries or malformed JSON: the importer already either rejected them or they
			// carry no JSON pointer channels to read.
		}

		// The JSON importer deliberately does not fetch an external .bin through a virtual
		// filesystem it does not own. The runtime already fetched every sidecar; move each
		// payload into its buffer slot and release the registry's copy.
		if (source.asset.buffers.size() < source.binaryIds.size())
			source.asset.buffers.resize(source.binaryIds.size());
		for (std::size_t index = 0; index < source.binaryIds.size(); ++index) {
			const Euph::Asset::AssetId binaryId = source.binaryIds[index];
			if (binaryId == 0)
				continue;
			const Euph::Asset::ResidentPayload* binaryPayload = cpuRegistry_.payload(binaryId);
			if (!binaryPayload || !binaryPayload->data) {
				fail(source.label + ": a .bin payload disappeared");
				return;
			}
			const auto binaryBytes =
				std::static_pointer_cast<std::vector<std::byte>>(binaryPayload->data);
			if (!binaryBytes) {
				fail(source.label + ": the .bin is not a byte payload");
				return;
			}
			source.asset.buffers[index] = std::move(*binaryBytes);
			cpuRegistry_.clearPayload(binaryId);
		}
		cpuRegistry_.clearPayload(source.documentId);
		source.parsed = true;
		Sandbox::log("glTF: '%s' %zu mesh(es), %zu material(s), %zu texture(s)", source.label.c_str(),
			source.asset.meshes.size(), source.asset.materials.size(),
			source.asset.textures.size());
	}
}


void GltfSceneView::createDrawsAndBuildUnits()
{
	buildUnits_.clear();
	draws_.clear();
	sceneGraph_.clearChildren();
	sceneNodes_.clear();
	sceneRoots_.clear();
	skins_.clear();

	for (std::size_t sourceIndex = 0; sourceIndex < sources_.size(); ++sourceIndex) {
		Source& source = sources_[sourceIndex];
		const std::size_t materialCount = source.asset.materials.size();
		std::vector<std::size_t> drawForMaterial(materialCount, std::numeric_limits<std::size_t>::max());
		source.materialDraws.assign(materialCount, std::numeric_limits<std::size_t>::max());
		std::size_t fallbackDraw = std::numeric_limits<std::size_t>::max();

		const auto ensureDraw = [&](std::uint32_t materialIndex) -> std::size_t {
			const bool hasMaterial = materialIndex != Lotte::Material::NoIndex
				&& materialIndex < materialCount;
			std::size_t& slot = hasMaterial ? drawForMaterial[materialIndex] : fallbackDraw;
			if (slot != std::numeric_limits<std::size_t>::max())
				return slot;
			auto draw = std::make_unique<MaterialDraw>();
			draw->mesh = std::make_unique<MeshData>(sceneLayout());
			if (hasMaterial) {
				const Lotte::Material::MaterialDescription& material =
					source.asset.materials[materialIndex];
				draw->name = material.name;
				draw->surface = surfaceOf(material);
				draw->baseColour = draw->surface.baseColour;
				draw->state = material.state;
				// Blended materials are drawn after the opaque queue; they are not dropped anymore.
				draw->drawable = true;
				draw->transmissive = material.transmissionFactor > 0.0f
					|| material.thicknessFactor > 0.0f
					|| material.has(Lotte::Material::MaterialFeature::Transmission);
				draw->textures.baseColour = textureForMaterial(source, materialIndex,
					Lotte::Material::TextureSlot::BaseColour);
				draw->textures.metallicRoughness = textureForMaterial(source, materialIndex,
					Lotte::Material::TextureSlot::MetallicRoughness);
				draw->textures.normal = textureForMaterial(source, materialIndex,
					Lotte::Material::TextureSlot::Normal);
				draw->textures.occlusion = textureForMaterial(source, materialIndex,
					Lotte::Material::TextureSlot::Occlusion);
				draw->textures.emissive = textureForMaterial(source, materialIndex,
					Lotte::Material::TextureSlot::Emissive);
				draw->textures.heightMap = textureForMaterial(source, materialIndex,
					Lotte::Material::TextureSlot::HeightMap);
				draw->textures.clearcoat = textureForMaterial(source, materialIndex,
					Lotte::Material::TextureSlot::Clearcoat);
				draw->textures.clearcoatRoughness = textureForMaterial(source, materialIndex,
					Lotte::Material::TextureSlot::ClearcoatRoughness);
				draw->textures.clearcoatNormal = textureForMaterial(source, materialIndex,
					Lotte::Material::TextureSlot::ClearcoatNormal);
				draw->textures.sheenColour = textureForMaterial(source, materialIndex,
					Lotte::Material::TextureSlot::SheenColour);
				draw->textures.sheenRoughness = textureForMaterial(source, materialIndex,
					Lotte::Material::TextureSlot::SheenRoughness);
				draw->textures.transmission = textureForMaterial(source, materialIndex,
					Lotte::Material::TextureSlot::Transmission);
				draw->textures.thickness = textureForMaterial(source, materialIndex,
					Lotte::Material::TextureSlot::Thickness);
				draw->textures.iridescence = textureForMaterial(source, materialIndex,
					Lotte::Material::TextureSlot::Iridescence);
				draw->textures.iridescenceThickness = textureForMaterial(source, materialIndex,
					Lotte::Material::TextureSlot::IridescenceThickness);
				draw->textures.anisotropy = textureForMaterial(source, materialIndex,
					Lotte::Material::TextureSlot::Anisotropy);
				draw->textures.specular = textureForMaterial(source, materialIndex,
					Lotte::Material::TextureSlot::Specular);
				draw->textures.specularColour = textureForMaterial(source, materialIndex,
					Lotte::Material::TextureSlot::SpecularColour);
				draw->textures.multiscatterColour = textureForMaterial(source, materialIndex,
					Lotte::Material::TextureSlot::MultiscatterColour);
				draw->materialSurface = Lotte::Gfx::materialSurfaceUniforms(material);
				draw->samplers = Lotte::Gfx::materialSamplerDescriptions(material);
			}
			slot = draws_.size();
			draws_.push_back(std::move(draw));
			if (hasMaterial)
				source.materialDraws[materialIndex] = slot;
			return slot;
		};

		const auto visit = [&](std::uint32_t nodeIndex, const glm::mat4& parentWorld) {
			const auto self = [&](std::uint32_t index, const glm::mat4& parent,
				std::uint32_t parentNode, auto&& recurse) -> std::uint32_t {
				if (index >= source.asset.nodes.size())
					return std::numeric_limits<std::uint32_t>::max();
				const Lotte::Asset::GltfNode& node = source.asset.nodes[index];
				const glm::mat4 world = parent * localTransform(node);
				const std::uint32_t sceneNode = static_cast<std::uint32_t>(sceneNodes_.size());
				auto transform = std::make_shared<Lotte::Scene::SceneTransform>(node.name);
				transform->setPosition(glm::dvec3(node.translation));
				transform->setRotation(glm::dquat(node.rotation.w, node.rotation.x,
					node.rotation.y, node.rotation.z));
				transform->setScale(glm::dvec3(node.scale));
				if (parentNode < sceneNodes_.size())
					sceneNodes_[parentNode].transform->addChild(transform);
				else
					sceneGraph_.addChild(transform);
				NodeRecord record;
				record.transform = transform;
				record.baseTranslation = node.translation;
				record.baseRotation = node.rotation;
				record.baseScale = node.scale;
				record.sourceIndex = sourceIndex;
				record.documentNode = index;
				record.parent = parentNode;
				sceneNodes_.push_back(std::move(record));
				if (node.mesh != Lotte::Material::NoIndex
					&& node.mesh < source.asset.meshes.size()) {
					const Lotte::Asset::GltfMesh& mesh = source.asset.meshes[node.mesh];
					for (std::uint32_t primitive = 0; primitive < mesh.primitives.size();
						++primitive) {
						const Lotte::Asset::GltfPrimitive& part = mesh.primitives[primitive];
						const std::size_t draw = ensureDraw(part.material);
						if (!draws_[draw]->drawable)
							continue;
						buildUnits_.push_back(BuildUnit{ sourceIndex, draw, node.mesh,
							primitive, world, sceneNode });
					}
				}
				for (std::uint32_t child : node.children) {
					const std::uint32_t childNode = recurse(child, world, sceneNode, recurse);
					if (childNode != std::numeric_limits<std::uint32_t>::max())
						sceneNodes_[sceneNode].children.push_back(childNode);
				}
				return sceneNode;
			};
			const std::uint32_t root = self(nodeIndex, parentWorld,
				std::numeric_limits<std::uint32_t>::max(), self);
			if (root != std::numeric_limits<std::uint32_t>::max())
				sceneRoots_.push_back(root);
		};

		std::uint32_t sceneIndex = source.asset.defaultScene;
		if (sceneIndex >= source.asset.scenes.size())
			sceneIndex = source.asset.scenes.empty() ? Lotte::Material::NoIndex : 0;
		if (sceneIndex != Lotte::Material::NoIndex) {
			for (std::uint32_t root : source.asset.scenes[sceneIndex].roots)
				visit(root, glm::mat4(1.0f));
		} else {
			for (std::uint32_t node = 0; node < source.asset.nodes.size(); ++node)
				visit(node, glm::mat4(1.0f));
		}

		// The skin bridge: one `SceneSkinNode` per glTF skin, its joints reached through the
		// scene nodes built above. The palette is primed with the bind pose here, before the
		// first `buildOneUnit` bakes a skinned primitive.
		for (std::uint32_t skinIndex = 0; skinIndex < source.asset.skins.size(); ++skinIndex) {
			const Lotte::Asset::GltfSkin& gltfSkin = source.asset.skins[skinIndex];
			if (gltfSkin.joints.empty())
				continue;
			auto skinNode = std::make_shared<Lotte::Scene::SceneSkinNode>(gltfSkin.name);
			std::vector<std::shared_ptr<Lotte::Scene::SceneNode>> joints;
			joints.reserve(gltfSkin.joints.size());
			for (std::uint32_t joint : gltfSkin.joints) {
				std::shared_ptr<Lotte::Scene::SceneNode> sceneJoint;
				for (const NodeRecord& record : sceneNodes_) {
					if (record.sourceIndex == sourceIndex && record.documentNode == joint) {
						sceneJoint = record.transform;
						break;
					}
				}
				if (!sceneJoint)
					Sandbox::log("glTF: skin %u joint node %u is not in the scene",
						skinIndex, joint);
				joints.push_back(std::move(sceneJoint));
			}
			skinNode->setJoints(std::move(joints));
			std::string bindProblem;
			std::vector<glm::mat4> inverseBinds;
			if (!Lotte::Asset::readInverseBindMatrices(source.asset, skinIndex,
					inverseBinds, &bindProblem)) {
				Sandbox::log("glTF: skin %u binds identity: %s", skinIndex,
					bindProblem.c_str());
				inverseBinds.assign(gltfSkin.joints.size(), glm::mat4(1.0f));
			}
			skinNode->setInverseBindMatrices(std::move(inverseBinds));
			sceneGraph_.addChild(skinNode);
			skinNode->update(Lotte::Scene::SceneUpdateContext {});
			const std::uint32_t runtime = static_cast<std::uint32_t>(skins_.size());
			skins_.push_back(SkinRuntime{ sourceIndex, skinIndex, skinNode });
			for (BuildUnit& unit : buildUnits_) {
				if (unit.source != sourceIndex || unit.node >= sceneNodes_.size())
					continue;
				const NodeRecord& node = sceneNodes_[unit.node];
				if (node.sourceIndex != sourceIndex
					|| node.documentNode >= source.asset.nodes.size())
					continue;
				if (source.asset.nodes[node.documentNode].skin == skinIndex)
					unit.skin = runtime;
			}
		}
	}
	// Fold child bounds into their parents so a parent's cull test is conservative for its whole
	// subtree. Reverse order is a bottom-up walk because children are created after their parent.
	for (auto node = sceneNodes_.rbegin(); node != sceneNodes_.rend(); ++node) {
		if (node->parent < sceneNodes_.size())
			sceneNodes_[node->parent].bounds.unionWith(node->bounds);
	}
	Lotte::Scene::updateScene(sceneGraph_, Lotte::Scene::SceneUpdateContext {});
	Sandbox::log("glTF: %zu draw(s), %zu primitive unit(s), %zu scene node(s)",
		draws_.size(), buildUnits_.size(), sceneNodes_.size());
	buildCursor_ = 0;
}

void GltfSceneView::collectLights()
{
	lights_ = Lotte::Gfx::PunctualLightBlock {};
	spotShadowArray_ = Lotte::Gfx::SpotShadowArray {};
	pointShadowArray_ = Lotte::Gfx::PointShadowArray {};
	spotLightIndex_ = Lotte::Material::NoIndex;
	pointLightIndex_ = Lotte::Material::NoIndex;
	std::uint32_t punctual = 0;
	bool authored = false;
	for (const Source& source : sources_)
		for (const Lotte::Asset::GltfLight& light : source.asset.lights)
			if (light.intensity > 0.0f)
				authored = true;

	for (const Source& source : sources_) {
		std::uint32_t sceneIndex = source.asset.defaultScene;
		if (sceneIndex >= source.asset.scenes.size())
			sceneIndex = source.asset.scenes.empty() ? Lotte::Material::NoIndex : 0;
		const auto visit = [&](std::uint32_t nodeIndex, const glm::mat4& parent,
			auto&& recurse) -> void {
			if (nodeIndex >= source.asset.nodes.size())
				return;
			const Lotte::Asset::GltfNode& node = source.asset.nodes[nodeIndex];
			const glm::mat4 world = parent * localTransform(node);
			if (node.light != Lotte::Material::NoIndex
				&& node.light < source.asset.lights.size()) {
				const Lotte::Asset::GltfLight& light = source.asset.lights[node.light];
				const float fallback = authored ? 0.0f : 2.5f;
				const float intensity = light.intensity > 0.0f ? light.intensity : fallback;
				if (light.kind == Lotte::Asset::GltfLightKind::Directional) {
					if (light.intensity > 0.0f) {
						// glTF's local `-Z` is the direction the light emits *towards* the scene.
						// `FrameUniforms::lightDirection` is the opposite convention: the direction
						// from the surface towards the light.
						const glm::vec3 emitDirection = glm::normalize(
							glm::mat3(world) * glm::vec3(0.0f, 0.0f, -1.0f));
						frame_.lightDirection = glm::fvec4(-emitDirection, 0.0f);
						frame_.lightColour = glm::fvec4(light.colour * intensity, 0.0f);
					}
				} else if (intensity > 0.0f && light.name != "HDRI_SKY"
					&& punctual < Lotte::Gfx::MaxPunctualLights) {
					Lotte::Gfx::GpuPunctualLight gpu;
					const glm::vec3 position = glm::vec3(world[3]);
					gpu.positionRange = glm::fvec4(position, intensity);
					gpu.colourIntensity = glm::fvec4(light.colour,
						light.range > 0.0f ? light.range : 8.0f);
					const glm::vec3 direction = glm::normalize(
						glm::mat3(world) * glm::vec3(0.0f, 0.0f, -1.0f));
					gpu.directionKind = glm::fvec4(direction,
						light.kind == Lotte::Asset::GltfLightKind::Spot ? 1.0f : 0.0f);
					gpu.cone.x = std::cos(light.innerConeRadians);
					gpu.cone.y = std::cos(light.outerConeRadians > 0.0f
						? light.outerConeRadians : 0.7853982f);
					lights_.positionRange[punctual] = gpu.positionRange;
					lights_.colourIntensity[punctual] = gpu.colourIntensity;
					lights_.directionKind[punctual] = gpu.directionKind;
					lights_.cone[punctual] = gpu.cone;
					if (light.kind == Lotte::Asset::GltfLightKind::Spot
						&& spotShadowArray_.count() < Lotte::Gfx::MaxSpotShadowLights) {
						Lotte::Gfx::SpotShadowMapDescription spot;
						spot.position = position;
						spot.direction = direction;
						spot.outerConeCosine = gpu.cone.y;
						spot.farPlane = light.range > 0.0f ? light.range : 32.0f;
						spot.resolution = 1024;
						spotShadowArray_.configure(spotShadowArray_.count(), punctual, spot);
						if (spotLightIndex_ == Lotte::Material::NoIndex)
							spotLightIndex_ = punctual;
					}
					++punctual;
				}
			}
			// Some glTF exports carry lamp fixtures as empty nodes but omit the punctual-light
			// references (the shipped Sponza is one: every KHR light intensity is zero and no node
			// points at one). Treat a `lamp_light*` fixture as a warm point light only when the
			// document supplied no active light at all, so authored lights always win.
			if (!authored && node.light == Lotte::Material::NoIndex
				&& node.name.find("lamp_light") != std::string::npos
				&& punctual < Lotte::Gfx::MaxPunctualLights) {
				Lotte::Gfx::GpuPunctualLight gpu;
				const glm::vec3 position = glm::vec3(world[3]);
				gpu.positionRange = glm::fvec4(position, 6.0f);
				gpu.colourIntensity = glm::fvec4(1.0f, 0.46f, 0.15f, 9.0f);
				gpu.directionKind = glm::fvec4(0.0f, -1.0f, 0.0f, 0.0f);
				gpu.cone = glm::fvec4(1.0f, 0.0f, 0.0f, 0.0f);
				lights_.positionRange[punctual] = gpu.positionRange;
				lights_.colourIntensity[punctual] = gpu.colourIntensity;
				lights_.directionKind[punctual] = gpu.directionKind;
				lights_.cone[punctual] = gpu.cone;
				++punctual;
			}
			for (std::uint32_t child : node.children)
				recurse(child, world, recurse);
		};
		if (sceneIndex != Lotte::Material::NoIndex)
			for (std::uint32_t root : source.asset.scenes[sceneIndex].roots)
				visit(root, glm::mat4(1.0f), visit);
	}
	lights_.count.x = punctual;
	// Snapshot point lights into the multi-light atlas up to the fixed array capacity. The shader
	// selects a slot by `pointShadowArrayParameters[slot].w` and picks the cube face from the
	// direction to the receiver.
	for (std::uint32_t index = 0; index < punctual; ++index) {
		if (lights_.directionKind[index].w <= 0.5f
			&& pointShadowArray_.count() < Lotte::Gfx::MaxPointShadowLights) {
			Lotte::Gfx::PointShadowMapDescription point;
			point.resolution = pointShadowFaceSize;
			point.position = glm::vec3(lights_.positionRange[index]);
			point.range = lights_.colourIntensity[index].w > 0.0f
				? lights_.colourIntensity[index].w : 8.0f;
			pointShadowArray_.configure(pointShadowArray_.count(), index, point);
			if (pointLightIndex_ == Lotte::Material::NoIndex)
				pointLightIndex_ = index;
		}
	}
	// One authored rectangular area light keeps the LTC polygon path live in the Sponza demo:
	// a warm ceiling panel over the central bay. It is deliberately modest so the sun and the
	// skybox remain the primary lighting. Other models must not inherit a fixture floating at
	// Sponza's coordinates.
	if (sponza_ && Lotte::Gfx::MaxAreaLights > 0u) {
		lights_.areaPositionWidth[0] = glm::fvec4(0.0f, 5.5f, 0.0f, 3.0f);
		lights_.areaRightHeight[0] = glm::fvec4(1.0f, 0.0f, 0.0f, 3.0f);
		lights_.areaUp[0] = glm::fvec4(0.0f, 0.0f, 1.0f, 0.0f);
		lights_.areaColour[0] = glm::fvec4(0.70f, 0.42f, 0.20f, 0.0f);
		lights_.areaCount.x = 1u;
	}
	Sandbox::log("Scene: %u punctual light(s), %u area light(s), %s", punctual,
		lights_.areaCount.x, authored ? "authored" : "fixture fallback");

	// A SUN is always available: the hand-authored fallback above guarantees a direction, and the
	// shadow target is already created. The map's centre covers Sponza's playable interior; the
	// radius is deliberately larger than the corridor so a wall does not fall out of the light box.
	Lotte::Gfx::DirectionalShadowMapDescription shadowDescription;
	Lotte::Gfx::applyShadowTier(shadowDescription, shadowQuality_);
	shadowDescription.filterMode = shadowFilter_;
	shadowDescription.lightDirection = glm::vec3(frame_.lightDirection);
	shadowDescription.centre = sponza_ ? glm::vec3(0.0f, 4.0f, 0.0f) : glm::vec3(0.0f);
	shadowDescription.radius = sponza_ ? 24.0f : 10.0f;
	shadowDescription.distance = shadowDescription.radius * 2.0f;
	shadowDescription.nearPlane = 0.1f;
	shadowDescription.farPlane = shadowDescription.radius * 5.0f + 8.0f;
	for (Lotte::Gfx::DirectionalShadowMap& map : shadowMaps_) {
		map.configureCamera(shadowDescription);
		map.applyTo(frame_, 0u);
	}
	staticShadowsDirty_ = true;
	cachedCascadeValid_.fill(false);
}

void GltfSceneView::queueTextures()
{
	for (TextureRecord& texture : textures_) {
		if (texture.failed)
			continue;
		const Euph::Asset::ResidencyState state = cpuRegistry_.state(texture.id);
		if (state == Euph::Asset::ResidencyState::Failed) {
			texture.failed = true;
			continue;
		}
		if (state == Euph::Asset::ResidencyState::Known
			|| state == Euph::Asset::ResidencyState::Missing) {
			scheduler_->request(texture.id, Euph::Asset::StreamPriority { 5 });
		}
	}
}

const Lotte::Gfx::SkinPalette* GltfSceneView::skinPaletteFor(const BuildUnit& unit) const noexcept
{
	if (unit.skin >= skins_.size() || !skins_[unit.skin].node)
		return nullptr;
	return &skins_[unit.skin].node->palette();
}

void GltfSceneView::buildOneUnit()
{
	if (buildCursor_ >= buildUnits_.size())
		return;
	BuildUnit& unit = buildUnits_[buildCursor_++];
	if (unit.source >= sources_.size() || unit.draw >= draws_.size())
		return;
	Source& source = sources_[unit.source];
	MaterialDraw& draw = *draws_[unit.draw];
	if (!draw.drawable)
		return;

	std::string problem;
	const std::optional<MeshData> built = Lotte::Asset::buildPrimitive(source.asset, unit.mesh,
		unit.primitive, {}, &problem);
	if (!built) {
		Sandbox::log("glTF: primitive %u/%u skipped: %s", unit.mesh, unit.primitive,
			problem.c_str());
		return;
	}
	std::shared_ptr<Lotte::Gfx::MorphTargetSet> morphTargets;
	if (!source.asset.meshes[unit.mesh].primitives[unit.primitive].targets.empty()) {
		Lotte::Gfx::MorphTargetSet targets;
		std::string morphProblem;
		if (!Lotte::Asset::buildMorphTargetSet(source.asset, unit.mesh, unit.primitive,
				targets, &morphProblem)) {
			Sandbox::log("glTF: primitive %u/%u morph targets skipped: %s", unit.mesh,
				unit.primitive, morphProblem.c_str());
		} else if (targets.targetCount() > 0u) {
			morphTargets = std::make_shared<Lotte::Gfx::MorphTargetSet>(std::move(targets));
		}
	}
	const Lotte::Gfx::SkinPalette* skinPalette = skinPaletteFor(unit);
	if (skinPalette != nullptr && skins_[unit.skin].node)
		unit.skinRevision = skins_[unit.skin].node->revision();
	const glm::mat3 normalMatrix = glm::transpose(glm::inverse(glm::mat3(unit.world)));
	const std::uint32_t base = static_cast<std::uint32_t>(draw.mesh->vertexCount());
	unit.vertexStart = base;
	unit.vertexCount = built->vertexCount();
	Elv::Util::Aabb bounds;
	float position[3] { 0.0f, 0.0f, 0.0f };
	float normal[3] { 0.0f, 1.0f, 0.0f };
	float tangent[4] { 0.0f, 0.0f, 0.0f, 0.0f };
	float colour[4] { 1.0f, 1.0f, 1.0f, 1.0f };
	float uv[2] { 0.0f, 0.0f };
	float uv1[2] { 0.0f, 0.0f };
	for (std::uint32_t vertex = 0; vertex < built->vertexCount(); ++vertex) {
		position[0] = position[1] = position[2] = 0.0f;
		normal[0] = 0.0f; normal[1] = 1.0f; normal[2] = 0.0f;
		tangent[0] = tangent[1] = tangent[2] = tangent[3] = 0.0f;
		colour[0] = colour[1] = colour[2] = colour[3] = 1.0f;
		uv[0] = uv[1] = 0.0f;
		uv1[0] = uv1[1] = 0.0f;
		built->vertexChannel(vertex, VertexChannel::Position, std::span<float>(position, 3));
		built->vertexChannel(vertex, VertexChannel::Normal, std::span<float>(normal, 3));
		built->vertexChannel(vertex, VertexChannel::Tangent, std::span<float>(tangent, 4));
		built->vertexChannel(vertex, VertexChannel::Colour0, std::span<float>(colour, 4));
		built->vertexChannel(vertex, VertexChannel::TexCoord0, std::span<float>(uv, 2));
		built->vertexChannel(vertex, VertexChannel::TexCoord1, std::span<float>(uv1, 2));
		bakeVertexTransform(*built, vertex, unit.world, normalMatrix, skinPalette, position,
			normal, tangent);
		const glm::vec3 worldPosition(position[0], position[1], position[2]);
		bounds.minimum = glm::min(bounds.minimum, worldPosition);
		bounds.maximum = glm::max(bounds.maximum, worldPosition);
		const float transformed[3] { position[0], position[1], position[2] };
		const float normalValues[3] { normal[0], normal[1], normal[2] };
		const float tangentValues[4] { tangent[0], tangent[1], tangent[2], tangent[3] };
		const std::uint32_t index = draw.mesh->pushVertex();
		draw.mesh->setVertexChannel(index, VertexChannel::Position,
			std::span<const float>(transformed, 3));
		draw.mesh->setVertexChannel(index, VertexChannel::Normal,
			std::span<const float>(normalValues, 3));
		draw.mesh->setVertexChannel(index, VertexChannel::Tangent,
			std::span<const float>(tangentValues, 4));
		draw.mesh->setVertexChannel(index, VertexChannel::Colour0,
			std::span<const float>(colour, 4));
		draw.mesh->setVertexChannel(index, VertexChannel::TexCoord0,
			std::span<const float>(uv, 2));
		draw.mesh->setVertexChannel(index, VertexChannel::TexCoord1,
			std::span<const float>(uv1, 2));
	}
	const std::uint32_t material = source.asset.meshes[unit.mesh].primitives[unit.primitive].material;
	draw.mesh->openSubmesh(material);
	const std::span<const std::uint32_t> indices = built->indices();
	for (std::uint32_t index : indices)
		draw.mesh->pushIndex(base + index);
	const Lotte::Gfx::MeshSubmesh submesh = draw.mesh->closeSubmesh();
	if (submesh.indexCount != 0 && !bounds.isEmpty()) {
		DrawItem item;
		item.range.indexOffset = submesh.indexOffset;
		item.range.indexCount = submesh.indexCount;
		item.bounds = bounds;
		item.primitive = unit.primitive;
		item.vertexBase = base;
		item.meshName = source.asset.meshes[unit.mesh].name;
		item.morphTargets = morphTargets;
		if (item.morphTargets) {
			item.baseMorphWeights.assign(item.morphTargets->weights().begin(),
				item.morphTargets->weights().end());
		}
		if (item.morphTargets && unit.node < sceneNodes_.size()) {
			item.morphNode = std::make_shared<Lotte::Scene::SceneMorphNode>();
			item.morphNode->setMorphTargets(item.morphTargets);
			sceneNodes_[unit.node].transform->addChild(item.morphNode);
		}
		// `EXT_mesh_gpu_instancing`: the node becomes one instanced draw of these vertices, one
		// `InstanceRecord` per instance of its document node. `bInstanced=0` leaves the records
		// empty, which keeps the single node-transform draw the extension is an addition to.
		if (instancedPass_.isValid() && unit.node < sceneNodes_.size()) {
			const NodeRecord& sceneNode = sceneNodes_[unit.node];
			if (sceneNode.documentNode < source.asset.nodes.size()) {
				item.instanceRecords = instanceRecordsOf(source.asset,
					source.asset.nodes[sceneNode.documentNode], unit.world);
			}
		}
		if (!item.instanceRecords.empty()) {
			// The copies move and scale the baked geometry, so the cull box is the union of every
			// instance's transformed box; the base node's box alone would cull a scaled copy.
			Elv::Util::Aabb instanceBounds;
			for (const Lotte::Gfx::InstanceRecord& record : item.instanceRecords) {
				for (const glm::vec3& corner : bounds.corners()) {
					instanceBounds.expandToInclude(glm::vec3(record.model
						* glm::vec4(corner.x, corner.y, corner.z, 1.0f)));
				}
			}
			if (!instanceBounds.isEmpty())
				item.bounds = instanceBounds;
			item.range.instanceCount = static_cast<std::uint32_t>(item.instanceRecords.size());
		}
		const Elv::Util::Aabb itemBounds = item.bounds;
		draw.items.push_back(std::move(item));
		if (unit.node < sceneNodes_.size()) {
			NodeRecord& node = sceneNodes_[unit.node];
			node.items.push_back(NodeRecord::Item{ unit.draw, draw.items.size() - 1u });
			node.bounds.unionWith(itemBounds);
		}
	}
}

void GltfSceneView::initializeAnimations()
{
	animationsInitialized_ = true;
	animationManager_.clear();
	animationTime_ = 0.0;
	materialAnimations_.clear();
	for (std::size_t sourceIndex = 0; sourceIndex < sources_.size(); ++sourceIndex) {
		const Source& source = sources_[sourceIndex];
		for (const Lotte::Asset::GltfAnimationClip& clip : source.asset.animationClips) {
			auto animation = std::make_shared<Lotte::Scene::SceneAnimation>();
			animation->name = clip.name;
			animation->loop = loopAnimations_;
			for (const Lotte::Asset::GltfAnimationChannel& channel : clip.channels) {
				if (channel.node == Lotte::Material::NoIndex)
					continue;
				std::uint32_t sceneNode = std::numeric_limits<std::uint32_t>::max();
				for (std::size_t index = 0; index < sceneNodes_.size(); ++index) {
					if (sceneNodes_[index].sourceIndex == sourceIndex
					        && sceneNodes_[index].documentNode == channel.node) {
						sceneNode = static_cast<std::uint32_t>(index);
						break;
					}
				}
				if (sceneNode == std::numeric_limits<std::uint32_t>::max()
				        || !sceneNodes_[sceneNode].transform)
					continue;
				const std::vector<glm::vec4> rawTimes =
				    readFloatAccessor(source.asset, channel.inputAccessor);
				const std::vector<glm::vec4> rawValues =
				    readFloatAccessor(source.asset, channel.outputAccessor);
				if (rawTimes.empty() || rawValues.empty())
					continue;
				const bool cubic = channel.interpolation
				                   == Lotte::Asset::GltfAnimationInterpolation::CubicSpline;
				if (channel.path == Lotte::Asset::GltfAnimationPath::Weights) {
					if (channel.outputAccessor >= source.asset.accessors.size()
					        || source.asset.accessors[channel.outputAccessor].shape
					        != Lotte::Asset::AccessorShape::Scalar)
						continue;
					const std::size_t keyCount = rawTimes.size();
					const std::size_t factor = cubic ? 3u : 1u;
					if (rawValues.size() % (keyCount * factor) != 0)
						continue;
					const std::size_t weightCount = rawValues.size() / (keyCount * factor);
					if (weightCount == 0)
						continue;
					std::vector<Lotte::Scene::SceneAnimationKey> keys;
					keys.reserve(keyCount);
					for (std::size_t key = 0; key < keyCount; ++key) {
						Lotte::Scene::SceneAnimationKey sample;
						sample.time = rawTimes[key].x;
						sample.weights.resize(weightCount, 0.0f);
						const std::size_t base = cubic
						                         ? key * 3u * weightCount + weightCount
						                         : key * weightCount;
						for (std::size_t target = 0; target < weightCount; ++target)
							sample.weights[target] = rawValues[base + target].x;
						keys.push_back(std::move(sample));
					}
					const Lotte::Scene::SceneAnimationInterpolation interpolation =
					    channel.interpolation == Lotte::Asset::GltfAnimationInterpolation::Step
					    ? Lotte::Scene::SceneAnimationInterpolation::Step
					    : Lotte::Scene::SceneAnimationInterpolation::Linear;
					for (const NodeRecord::Item& reference : sceneNodes_[sceneNode].items) {
						if (reference.draw >= draws_.size() || !draws_[reference.draw]
						        || reference.item >= draws_[reference.draw]->items.size())
							continue;
						const DrawItem& item = draws_[reference.draw]->items[reference.item];
						if (!item.morphNode)
							continue;
						Lotte::Scene::SceneAnimationTrack track;
						track.target = item.morphNode->id();
						track.path = Lotte::Scene::SceneAnimationPath::MorphWeights;
						track.interpolation = interpolation;
						track.keys = keys;
						animation->tracks.push_back(std::move(track));
					}
					animation->duration = std::max(animation->duration,
					                               static_cast<double>(rawTimes.back().x));
					continue;
				}
				if (channel.path != Lotte::Asset::GltfAnimationPath::Translation
				        && channel.path != Lotte::Asset::GltfAnimationPath::Rotation
				        && channel.path != Lotte::Asset::GltfAnimationPath::Scale)
					continue;
				std::vector<glm::vec4> values = rawValues;
				if (cubic) {
					if (rawValues.size() < rawTimes.size() * 3u)
						continue;
					values.clear();
					values.reserve(rawTimes.size());
					for (std::size_t key = 0; key < rawTimes.size(); ++key)
						values.push_back(rawValues[key * 3u + 1u]);
				} else if (values.size() < rawTimes.size()) {
					continue;
				}
				Lotte::Scene::SceneAnimationTrack track;
				track.target = sceneNodes_[sceneNode].transform->id();
				switch (channel.path) {
				case Lotte::Asset::GltfAnimationPath::Translation:
					track.path = Lotte::Scene::SceneAnimationPath::Translation;
					break;
				case Lotte::Asset::GltfAnimationPath::Rotation:
					track.path = Lotte::Scene::SceneAnimationPath::Rotation;
					break;
				case Lotte::Asset::GltfAnimationPath::Scale:
					track.path = Lotte::Scene::SceneAnimationPath::Scale;
					break;
				case Lotte::Asset::GltfAnimationPath::Weights:
					break;
				}
				track.interpolation = channel.interpolation
				                      == Lotte::Asset::GltfAnimationInterpolation::Step
				                      ? Lotte::Scene::SceneAnimationInterpolation::Step
				                      : Lotte::Scene::SceneAnimationInterpolation::Linear;
				track.keys.reserve(rawTimes.size());
				for (std::size_t key = 0; key < rawTimes.size(); ++key) {
					Lotte::Scene::SceneAnimationKey sample;
					sample.time = rawTimes[key].x;
					sample.value = glm::dvec4(values[key]);
					track.keys.push_back(sample);
				}
				if (channel.path == Lotte::Asset::GltfAnimationPath::Rotation) {
					// `SceneAnimation` expects xyzw in `dvec4` and constructs the quaternion
					// with w first; `glm::vec4` already stores xyzw in that order.
				}
				animation->duration = std::max(animation->duration,
				                               static_cast<double>(rawTimes.back().x));
				animation->tracks.push_back(std::move(track));
			}
			if (!animation->tracks.empty())
				animationManager_.add(std::move(animation));
		}
		for (const Source::PointerAnimation& pointer : source.pointerAnimations) {
			if (pointer.material >= source.materialDraws.size())
				continue;
			const std::size_t draw = source.materialDraws[pointer.material];
			if (draw >= draws_.size())
				continue;
			const std::vector<glm::vec4> rawTimes = readFloatAccessor(source.asset,
			                                        pointer.inputAccessor);
			std::vector<glm::vec4> rawValues = readFloatAccessor(source.asset,
			                                   pointer.outputAccessor);
			if (rawTimes.empty() || rawValues.empty())
				continue;
			auto runtime = std::make_unique<MaterialAnimationRuntime>();
			runtime->draw = draw;
			runtime->times.reserve(rawTimes.size());
			for (const glm::vec4& value : rawTimes)
				runtime->times.push_back(value.x);
			if (pointer.interpolation == Lotte::Asset::GltfAnimationInterpolation::CubicSpline) {
				if (rawValues.size() < rawTimes.size() * 3u)
					continue;
				runtime->values.reserve(rawTimes.size());
				for (std::size_t key = 0; key < rawTimes.size(); ++key)
					runtime->values.push_back(rawValues[key * 3u + 1u]);
			} else {
				if (rawValues.size() < rawTimes.size())
					continue;
				runtime->values.assign(rawValues.begin(),
				                       rawValues.begin() + static_cast<std::ptrdiff_t>(rawTimes.size()));
			}
			runtime->duration = runtime->times.back();
			materialAnimations_.push_back(std::move(runtime));
		}
	}
	initializeVisemeClips();
}

void GltfSceneView::initializeVisemeClips()
{
	if (visemeSources_.empty() || io_ == nullptr)
		return;
	for (const SceneDescription::VisemeSource& source : visemeSources_) {
		Elv::Io::uDevice file = io_->openUnique(source.track.c_str(), Elv::Io::Mode::READ);
		if (!file || !file->isValid()) {
			Sandbox::log("Viseme: '%s' cannot be opened; track skipped", source.track.c_str());
			continue;
		}
		const Lotte::Asset::VisemeTrackReadResult read = Lotte::Asset::readVisemeTrack(*file);
		if (!read.ok()) {
			Sandbox::log("Viseme: '%s': %s", source.track.c_str(), read.message.c_str());
			continue;
		}
		// One clip for the whole line: the head's map and the teeth's map each contribute the
		// morph track of the mesh their `face` names, and the manager plays them together.
		auto animation = std::make_shared<Lotte::Scene::SceneAnimation>();
		animation->name = read.track->name;
		animation->loop = loopAnimations_;
		animation->duration = read.track->duration;
		for (const std::string& mapPath : source.maps) {
			std::istringstream input(readVirtualText(*io_, mapPath));
			Lotte::Asset::VisemeMap map;
			std::vector<Lotte::Material::ScriptDiagnostic> diagnostics;
			if (!Lotte::Asset::parseVisemeMap(input, map, &diagnostics)) {
				const std::string reason = diagnostics.empty()
					? std::string("parse failed")
					: std::to_string(diagnostics.front().line) + ": " + diagnostics.front().message;
				Sandbox::log("Viseme: '%s': %s", mapPath.c_str(), reason.c_str());
				continue;
			}
			for (const auto& holder : draws_) {
				if (!holder)
					continue;
				for (DrawItem& item : holder->items) {
					if (!item.morphTargets || !item.morphNode || item.meshName != map.face)
						continue;
					const Lotte::Asset::ClipRecord clip
						= Lotte::Asset::expandVisemeTrack(*read.track, map, *item.morphTargets);
					if (clip.tracks.empty() || clip.tracks.front().keys.empty())
						continue;
					Lotte::Scene::SceneAnimationTrack track;
					track.target = item.morphNode->id();
					track.path = Lotte::Scene::SceneAnimationPath::MorphWeights;
					track.interpolation = Lotte::Scene::SceneAnimationInterpolation::Linear;
					track.keys.reserve(clip.tracks.front().keys.size());
					for (const Lotte::Asset::ClipKey& key : clip.tracks.front().keys) {
						Lotte::Scene::SceneAnimationKey sample;
						sample.time = key.time;
						sample.weights = key.weights;
						track.keys.push_back(std::move(sample));
					}
					animation->tracks.push_back(std::move(track));
				}
			}
		}
		if (animation->tracks.empty()) {
			Sandbox::log("Viseme: '%s': no mesh matches a face in its %zu map(s); skipped",
				source.track.c_str(), source.maps.size());
			continue;
		}
		Sandbox::log("Viseme: '%s' expanded at load time: %zu morph track(s), %zu key(s), "
			"%zu weight(s) per key", source.track.c_str(), animation->tracks.size(),
			animation->tracks.front().keys.size(),
			animation->tracks.front().keys.front().weights.size());
		animationManager_.add(std::move(animation));
	}
}

void GltfSceneView::updateAnimations(float deltaSeconds)
{
	if (!animationsInitialized_ || deltaSeconds <= 0.0f)
		return;
	if (materialAnimations_.empty() && animationManager_.size() == 0)
		return;
	animationTime_ += deltaSeconds;
	for (const auto& holder : materialAnimations_) {
		if (!holder)
			continue;
		holder->time += deltaSeconds;
		if (holder->duration > 0.0f)
			holder->time = std::fmod(holder->time, holder->duration);
	}
	for (const auto& holder : draws_) {
		if (holder)
			holder->surface.baseColour = holder->baseColour;
	}
	for (const auto& animation : materialAnimations_) {
		if (!animation || animation->draw >= draws_.size() || !draws_[animation->draw])
			continue;
		draws_[animation->draw]->surface.baseColour = sampleAnimationTrack(animation->times,
		    animation->values, animation->time, Lotte::Asset::GltfAnimationInterpolation::Linear,
		    false);
	}
	if (animationManager_.size() == 0)
		return;
	for (NodeRecord& node : sceneNodes_) {
		if (!node.transform)
			continue;
		node.transform->setPosition(glm::dvec3(node.baseTranslation));
		node.transform->setRotation(glm::dquat(node.baseRotation.w, node.baseRotation.x,
		                                       node.baseRotation.y, node.baseRotation.z));
		node.transform->setScale(glm::dvec3(node.baseScale));
	}
	for (const auto& holder : draws_) {
		if (!holder)
			continue;
		for (DrawItem& item : holder->items) {
			if (!item.morphTargets)
				continue;
			for (std::uint32_t target = 0; target < item.morphTargets->targetCount(); ++target) {
				const float weight = target < item.baseMorphWeights.size()
				                     ? item.baseMorphWeights[target] : 0.0f;
				item.morphTargets->setWeight(target, weight);
			}
		}
	}
	Lotte::Scene::SceneUpdateContext context;
	context.simulationTime = animationTime_;
	context.deltaSeconds = deltaSeconds;
	animationManager_.update(sceneGraph_, context);
	Lotte::Scene::updateScene(sceneGraph_, context);
	std::vector<bool> dirtyDraws(draws_.size(), false);
	for (BuildUnit& unit : buildUnits_) {
		if (unit.source >= sources_.size() || unit.draw >= draws_.size()
		        || unit.node >= sceneNodes_.size() || !draws_[unit.draw]
		        || !draws_[unit.draw]->drawable || !sceneNodes_[unit.node].transform)
			continue;
		// A skinned primitive is baked from the joint palette, not from its own node: glTF
		// does not apply the referencing node's transform to a skinned mesh. The skin node
		// bumps its revision whenever an animated joint moved, which is the trigger here.
		if (skinPaletteFor(unit) != nullptr) {
			if (unit.skinRevision == skins_[unit.skin].node->revision())
				continue;
			rebuildUnitVertices(sources_[unit.source], *draws_[unit.draw], unit);
			dirtyDraws[unit.draw] = true;
			continue;
		}
		const glm::mat4 world = glm::mat4(sceneNodes_[unit.node].transform->worldMatrix());
		if (unit.world == world)
			continue;
		unit.world = world;
		rebuildUnitVertices(sources_[unit.source], *draws_[unit.draw], unit);
		dirtyDraws[unit.draw] = true;
	}
	if (!context_)
		return;
	Lotte::CommandBuffer& commands = context_->resources().commands();
	for (std::size_t index = 0; index < dirtyDraws.size(); ++index) {
		if (!dirtyDraws[index] || !draws_[index] || !draws_[index]->uploaded)
			continue;
		draws_[index]->uploaded->recordVertexUpdate(commands, *draws_[index]->mesh);
	}
}

void GltfSceneView::rebuildUnitVertices(Source& source, MaterialDraw& draw, BuildUnit& unit)
{
	if (unit.source >= sources_.size() || unit.draw >= draws_.size() || unit.vertexCount == 0)
		return;
	std::string problem;
	const std::optional<MeshData> built = Lotte::Asset::buildPrimitive(source.asset, unit.mesh,
		unit.primitive, {}, &problem);
	if (!built || built->vertexCount() != unit.vertexCount)
		return;
	const Lotte::Gfx::SkinPalette* skinPalette = skinPaletteFor(unit);
	if (skinPalette != nullptr && skins_[unit.skin].node)
		unit.skinRevision = skins_[unit.skin].node->revision();
	const glm::mat3 normalMatrix = glm::transpose(glm::inverse(glm::mat3(unit.world)));
	float position[3] { 0.0f, 0.0f, 0.0f };
	float normal[3] { 0.0f, 1.0f, 0.0f };
	float tangent[4] { 0.0f, 0.0f, 0.0f, 0.0f };
	float colour[4] { 1.0f, 1.0f, 1.0f, 1.0f };
	float uv[2] { 0.0f, 0.0f };
	float uv1[2] { 0.0f, 0.0f };
	for (std::uint32_t vertex = 0; vertex < built->vertexCount(); ++vertex) {
		position[0] = position[1] = position[2] = 0.0f;
		normal[0] = 0.0f; normal[1] = 1.0f; normal[2] = 0.0f;
		tangent[0] = tangent[1] = tangent[2] = tangent[3] = 0.0f;
		colour[0] = colour[1] = colour[2] = colour[3] = 1.0f;
		uv[0] = uv[1] = 0.0f;
		uv1[0] = uv1[1] = 0.0f;
		built->vertexChannel(vertex, VertexChannel::Position, std::span<float>(position, 3));
		built->vertexChannel(vertex, VertexChannel::Normal, std::span<float>(normal, 3));
		built->vertexChannel(vertex, VertexChannel::Tangent, std::span<float>(tangent, 4));
		built->vertexChannel(vertex, VertexChannel::Colour0, std::span<float>(colour, 4));
		built->vertexChannel(vertex, VertexChannel::TexCoord0, std::span<float>(uv, 2));
		built->vertexChannel(vertex, VertexChannel::TexCoord1, std::span<float>(uv1, 2));
		bakeVertexTransform(*built, vertex, unit.world, normalMatrix, skinPalette, position,
			normal, tangent);
		const float transformed[3] { position[0], position[1], position[2] };
		const float normalValues[3] { normal[0], normal[1], normal[2] };
		const float tangentValues[4] { tangent[0], tangent[1], tangent[2], tangent[3] };
		const std::uint32_t index = unit.vertexStart + vertex;
		draw.mesh->setVertexChannel(index, VertexChannel::Position,
			std::span<const float>(transformed, 3));
		draw.mesh->setVertexChannel(index, VertexChannel::Normal,
			std::span<const float>(normalValues, 3));
		draw.mesh->setVertexChannel(index, VertexChannel::Tangent,
			std::span<const float>(tangentValues, 4));
		draw.mesh->setVertexChannel(index, VertexChannel::Colour0,
			std::span<const float>(colour, 4));
		draw.mesh->setVertexChannel(index, VertexChannel::TexCoord0,
			std::span<const float>(uv, 2));
		draw.mesh->setVertexChannel(index, VertexChannel::TexCoord1,
			std::span<const float>(uv1, 2));
	}
}

void GltfSceneView::frameScene()
{
	if (sponza_ || waterViewer_ || !camera_)
		return;
	Elv::Util::Aabb bounds;
	for (const auto& holder : draws_) {
		if (!holder)
			continue;
		for (const DrawItem& item : holder->items) {
			if (!item.bounds.isEmpty())
				bounds.unionWith(item.bounds);
		}
	}
	if (bounds.isEmpty()) {
		Sandbox::log("Scene '%s': no bounds; keeping the fallback camera", sceneName_.c_str());
		return;
	}
	const glm::vec3 centre = bounds.centre();
	const float radius = std::max(glm::length(bounds.halfExtent()), 0.001f);
	// Three-quarter front view, slightly above: the conventional product-viewer angle.
	const glm::vec3 viewDirection = glm::normalize(glm::vec3(0.42f, 0.32f, 1.0f));
	const glm::vec3 forward = -viewDirection;
	const float aspect = target_.height() > 0
		? float(target_.width()) / float(target_.height()) : 1.0f;
	camera_->fovY = 1.0f;
	const float halfFovY = camera_->fovY * 0.5f;
	const float halfFovX = std::atan(std::tan(halfFovY) * aspect);
	const float halfFov = std::min(halfFovY, halfFovX);
	const float distance = radius / std::max(std::sin(halfFov), 0.05f) * 1.15f;
	camera_->pitch = std::clamp(std::asin(forward.y), -kPitchLimit, kPitchLimit);
	camera_->yaw = std::atan2(forward.x, -forward.z);
	camera_->position = centre - forward * distance;
	nearPlane_ = std::max(radius * 0.005f, 0.005f);
	farPlane_ = std::max(radius * 200.0f, 100.0f);
	moveSpeed_ = std::max(radius * 0.5f, 0.2f);
	cascadeFarPlane_ = distance + radius * 2.0f;
	// SSAO's world-space falloff and bias are scene-scale measurements. Sponza's 2.5-unit
	// contact radius would cover a whole Sample Asset cube and darken all indirect light to
	// black; scale both with the bounds radius instead.
	aoWorldRadius_ = std::clamp(radius * 0.12f, 0.02f, 2.5f);
	aoBias_ = aoWorldRadius_ * 0.008f;
	if (hdr_) {
		Lotte::Gfx::SsaoSettings ao = hdr_->description().ao;
		ao.worldRadius = aoWorldRadius_;
		ao.bias = aoBias_;
		ao.variant = ssaoVariant_;
		hdr_->setSsaoSettings(ao);
	}
	Sandbox::log("Scene '%s': bounds radius %.3f, camera %.3f units away, near %.3f far %.1f",
		sceneName_.c_str(), double(radius), double(distance), double(nearPlane_),
		double(farPlane_));
}

void GltfSceneView::uploadGeometry()
{
	if (geometryUploaded_)
		return;
	Lotte::CommandBuffer& commands = context_->resources().commands();
	for (const auto& holder : draws_) {
		MaterialDraw& draw = *holder;
		if (!draw.drawable || !draw.mesh || draw.mesh->indexCount() == 0)
			continue;
		const std::uint64_t bytes = static_cast<std::uint64_t>(draw.mesh->vertexBytes().size())
			+ static_cast<std::uint64_t>(draw.mesh->indexCount()) * sizeof(std::uint32_t);
		if (geometryGpuBytes_ + bytes > gpuBudget_ - gpuStreamer_.currentUsage()) {
			fail("the geometry does not fit in the configured GPU budget");
			return;
		}
		draw.uploaded = std::make_unique<Lotte::Gfx::UploadedMesh>(
			Lotte::Gfx::uploadMesh(commands, *draw.mesh));
		if (!draw.uploaded->isValid()) {
			draw.uploaded.reset();
			continue;
		}
		draw.geometryBytes = bytes;
		geometryGpuBytes_ += bytes;
		triangles_ += draw.mesh->indexCount() / 3u;
		for (DrawItem& item : draw.items) {
			if (item.morphTargets && !item.uploadedMorph) {
				item.uploadedMorph = std::make_unique<Lotte::Gfx::UploadedMorphTargets>(
					Lotte::Gfx::UploadedMorphTargets::create(context_->resources(),
						*item.morphTargets));
				if (!item.uploadedMorph->isValid()) {
					Sandbox::log("Morph: the morph target buffer could not be created; "
								 "the primitive uses its base vertices");
					item.uploadedMorph.reset();
				} else {
					geometryGpuBytes_ += item.uploadedMorph->byteSize();
				}
			}
			if (item.instanceRecords.empty())
				continue;
			item.instances = Lotte::Gfx::InstanceBuffer::create(context_->resources(),
				item.instanceRecords);
			if (!item.instances.isValid()) {
				Sandbox::log("Instancing: the instance buffer could not be created; "
							 "the item is drawn once");
				item.range.instanceCount = 1;
			}
			item.instanceRecords.clear();
			item.instanceRecords.shrink_to_fit();
		}
	}
	const Kld::HalStatus status = context_->submit();
	if (!status.ok()) {
		fail(std::string("geometry upload failed: ")
			+ (status.message != nullptr ? status.message : "no message"));
		return;
	}
	geometryUploaded_ = true;
	staticShadowsDirty_ = true;
	hasTransmissiveDraws_ = false;
	for (const auto& holder : draws_) {
		if (holder && holder->drawable && holder->uploaded && holder->uploaded->isValid()
			&& holder->transmissive) {
			hasTransmissiveDraws_ = true;
			break;
		}
	}
	Sandbox::log("glTF: uploaded %u triangle(s), %.1f MiB of vertex/index data", triangles_,
		double(geometryGpuBytes_) / (1024.0 * 1024.0));
}

void GltfSceneView::pumpGpu()
{
	for (TextureRecord& texture : textures_) {
		if (texture.failed || texture.gpuRequested)
			continue;
		const Euph::Asset::ResidencyState state = cpuRegistry_.state(texture.id);
		if (state == Euph::Asset::ResidencyState::Failed) {
			if (!texture.failed) {
				Sandbox::log("glTF texture failed (pump): %s (%s)", texture.path.c_str(),
					cpuRegistry_.failureMessage(texture.id).c_str());
				texture.failed = true;
			}
			continue;
		}
		if (state != Euph::Asset::ResidencyState::Resident
			&& state != Euph::Asset::ResidencyState::Evictable)
			continue;
		if (gpuStreamer_.requestTexture(texture.id, Lotte::Asset::TextureUploadOptions{ 16, true },
			Euph::Asset::StreamPriority{ 5 }))
			texture.gpuRequested = true;
		else
			texture.failed = true;
	}

	Lotte::Asset::GpuCommandBatch batch = gpuStreamer_.recordUploads(64ull << 20);
	if (batch.empty())
		return;
	batch.commands->getCommandBuffer().swapBuffers();
	const Kld::HalStatus status = batch.commands->submit(*context_->device());
	if (status.ok()) {
		gpuStreamer_.commitUploads(batch);
		gpuStreamer_.commitEvictions(batch);
		for (const auto& upload : batch.uploads)
			residency_.makeEvictable(upload.assetId);
	} else {
		gpuStreamer_.failUploads(batch, Lotte::Asset::GpuFailureReason::BackendRejected,
			status.message != nullptr ? status.message : "texture upload submission failed");
		gpuStreamer_.failEvictions(batch,
			status.message != nullptr ? status.message : "texture upload submission failed");
		Sandbox::log("glTF: texture upload failed: %s",
			status.message != nullptr ? status.message : "no message");
	}
	// The CPU decode payload is no longer the only copy once the GPU owns it, so mark it
	// evictable and let the runtime reclaim it under CPU budget pressure.
	residency_.evictUntilWithinBudget();
}


void GltfSceneView::updateProgress()
{
	std::size_t sourcesDone = 0;
	for (const Source& source : sources_) {
		bool resident = cpuRegistry_.state(source.documentId) == Euph::Asset::ResidencyState::Resident;
		for (Euph::Asset::AssetId binaryId : source.binaryIds) {
			if (binaryId != 0
				&& cpuRegistry_.state(binaryId) != Euph::Asset::ResidencyState::Resident)
				resident = false;
		}
		if (resident)
			++sourcesDone;
	}
	std::size_t residentTextures = 0;
	for (TextureRecord& texture : textures_) {
		const Euph::Asset::ResidencyState state = cpuRegistry_.state(texture.id);
		if (state == Euph::Asset::ResidencyState::Failed) {
			if (!texture.failed) {
				Sandbox::log("glTF texture failed: %s (%s)", texture.path.c_str(),
					cpuRegistry_.failureMessage(texture.id).c_str());
				texture.failed = true;
			}
			continue;
		}
		if (state == Euph::Asset::ResidencyState::Resident
			|| state == Euph::Asset::ResidencyState::Evictable)
			++residentTextures;
	}
	const float sourceFraction = sources_.empty() ? 1.0f
		: float(sourcesDone) / float(sources_.size());
	const float buildFraction = buildUnits_.empty() ? 1.0f
		: float(buildCursor_) / float(buildUnits_.size());
	const float textureFraction = textures_.empty() ? 1.0f
		: float(residentTextures) / float(textures_.size());
	const float gpuFraction = (geometryUploaded_ ? 0.5f : 0.0f)
		+ (textures_.empty() ? 0.5f
			: 0.5f * float(lastGpuProgress_.residentResources)
				/ float(std::max<std::size_t>(textures_.size(), 1)));
	progress_.fraction = std::clamp(0.15f * sourceFraction + 0.45f * buildFraction
		+ 0.25f * textureFraction + 0.15f * gpuFraction, 0.0f, 1.0f);
	progress_.assetsResident = lastCpuProgress_.residentAssets;
	progress_.assetsTotal = lastCpuProgress_.totalAssets;
	progress_.buildUnitsDone = buildCursor_;
	progress_.buildUnitsTotal = buildUnits_.size();
	progress_.texturesResident = residentTextures;
	progress_.texturesTotal = textures_.size();
	progress_.cpuBytes = lastCpuProgress_.cpuBytes;
	progress_.gpuBytes = geometryGpuBytes_ + gpuStreamer_.currentUsage();
	progress_.cpuBudget = cpuBudget_;
	progress_.gpuBudget = gpuBudget_;
	switch (phase_) {
	case Phase::Reading:
		progress_.stage = "Reading " + sceneName_ + " documents";
		break;
	case Phase::Parsing:
		progress_.stage = "Parsing glTF";
		break;
	case Phase::Building:
		progress_.stage = "Baking world-space geometry";
		break;
	case Phase::Uploading:
		progress_.stage = geometryUploaded_ ? "Uploading textures" : "Uploading geometry";
		break;
	case Phase::Ready:
		progress_.stage = "Scene ready";
		break;
	case Phase::Failed:
		progress_.stage = "Loading failed";
		break;
	}
	progress_.detail = std::to_string(progress_.buildUnitsDone) + "/"
		+ std::to_string(progress_.buildUnitsTotal) + " primitives, "
		+ std::to_string(residentTextures) + "/" + std::to_string(textures_.size())
		+ " textures, CPU " + std::to_string(progress_.cpuBytes >> 20) + " MiB/"
		+ std::to_string(progress_.cpuBudget >> 20) + " MiB, GPU "
		+ std::to_string(progress_.gpuBytes >> 20) + " MiB/"
		+ std::to_string(progress_.gpuBudget >> 20) + " MiB";
}


void GltfSceneView::update(float deltaSeconds)
{
	if (phase_ == Phase::Failed)
		return;
	if (phase_ == Phase::Ready) {
		updateAnimations(deltaSeconds);
		return;
	}
	if (!scheduler_ || !context_) {
		fail("the scene has no streaming runtime");
		return;
	}
	scheduler_->pollCompletions();

	if (phase_ == Phase::Reading) {
		bool ready = true;
		for (const Source& source : sources_) {
			if (cpuRegistry_.state(source.documentId) == Euph::Asset::ResidencyState::Failed) {
				fail(source.label + ": source loading failed");
				return;
			}
			if (cpuRegistry_.state(source.documentId) != Euph::Asset::ResidencyState::Resident)
				ready = false;
			for (Euph::Asset::AssetId binaryId : source.binaryIds) {
				if (binaryId == 0)
					continue;
				if (cpuRegistry_.state(binaryId) == Euph::Asset::ResidencyState::Failed) {
					fail(source.label + ": source loading failed");
					return;
				}
				if (cpuRegistry_.state(binaryId) != Euph::Asset::ResidencyState::Resident)
					ready = false;
			}
		}
		if (ready)
			phase_ = Phase::Parsing;
		updateProgress();
		return;
	}

	if (phase_ == Phase::Parsing) {
		parseSources();
		if (phase_ == Phase::Failed)
			return;
		createDrawsAndBuildUnits();
		collectLights();
		queueTextures();
		phase_ = Phase::Building;
		updateProgress();
		return;
	}

	if (phase_ == Phase::Building) {
		if (buildCursor_ < buildUnits_.size()) {
			buildOneUnit();
		} else {
			for (const auto& holder : draws_) {
				if (holder->mesh && holder->mesh->hasOpenSubmesh())
					holder->mesh->closeSubmesh();
			}
			// `buildOneUnit` fills each node's own item bounds; the parent fold in
			// `createDrawsAndBuildUnits` runs before any geometry exists, so fold again now that
			// the bounds are real. This is what lets subtree culling and the auto-framed camera
			// see a whole hierarchy's extent.
			for (auto node = sceneNodes_.rbegin(); node != sceneNodes_.rend(); ++node) {
				if (node->parent < sceneNodes_.size() && !node->bounds.isEmpty())
					sceneNodes_[node->parent].bounds.unionWith(node->bounds);
			}
			initializeAnimations();
			frameScene();
			phase_ = Phase::Uploading;
		}
		updateProgress();
		return;
	}

	if (phase_ == Phase::Uploading) {
		if (!geometryUploaded_)
			uploadGeometry();
		if (phase_ == Phase::Failed)
			return;
		pumpGpu();
		bool texturesDone = true;
		for (TextureRecord& texture : textures_) {
			if (texture.failed)
				continue;
			const Lotte::Asset::GpuResidencyState gpuState = gpuStreamer_.state(texture.id);
			if (gpuState == Lotte::Asset::GpuResidencyState::Failed) {
				Sandbox::log("glTF texture upload failed: %s (%s)", texture.path.c_str(),
					gpuStreamer_.failureMessage(texture.id).c_str());
				texture.failed = true;
				continue;
			}
			if (gpuState != Lotte::Asset::GpuResidencyState::Resident
				&& gpuState != Lotte::Asset::GpuResidencyState::Evictable)
				texturesDone = false;
		}
		if (texturesDone && geometryUploaded_) {
			phase_ = Phase::Ready;
			progress_.ready = true;
			progress_.fraction = 1.0f;
			updateProgress();
		}
		updateProgress();
	}
}


void GltfSceneView::loadSkybox()
{
	if (!skybox_.isValid() || io_ == nullptr || context_ == nullptr) {
		return;
	}
	const std::string path = "/skybox/cloudy/Cubemap_Sky_21-512x512.png";
	std::vector<std::byte> encoded;
	try {
		Elv::Io::uDevice file = io_->openUnique(path.c_str(), Elv::Io::Mode::READ);
		if (!file || !file->isValid()) {
			Sandbox::log("Skybox: %s is not mounted; using the clear colour", path.c_str());
			return;
		}
		encoded = file->readAllAsVector<std::byte>();
	} catch (const std::exception& error) {
		Sandbox::log("Skybox: cannot read %s: %s", path.c_str(), error.what());
		return;
	}
	Lotte::Gfx::Rgba8Image image;
	try {
		image = Lotte::Gfx::decodeImagePayload(encoded, "png");
	} catch (const std::exception& error) {
		Sandbox::log("Skybox: cannot decode %s: %s", path.c_str(), error.what());
		return;
	}
	const Euph::Media::Image::ImageDimensions dimensions = image.getDimensions();
	// The provided image is a horizontal cube cross on a 4 x 3 grid. The side faces occupy
	// the middle row and +Y / -Y sit above / below the second side face.
	if (dimensions.width < 4u || dimensions.height < 3u) {
		Sandbox::log("Skybox: %s is not a 4x3 cube cross", path.c_str());
		return;
	}
	const std::uint32_t faceSize = std::min(dimensions.width / 4u, dimensions.height / 3u);
	if (faceSize == 0 || dimensions.width != faceSize * 4u || dimensions.height != faceSize * 3u) {
		Sandbox::log("Skybox: %s has non-square cross cells (%ux%u)", path.c_str(),
			dimensions.width, dimensions.height);
		return;
	}
	const std::span<const Euph::Media::Image::PixelRGBA_U8> source = image.getPixels();
	const std::size_t rowBytes = std::size_t(faceSize) * 4u;
	auto copyFace = [&](std::size_t slot, std::uint32_t column, std::uint32_t row) {
		std::vector<std::uint8_t>& destination = skyFaceData_[slot];
		destination.resize(rowBytes * faceSize);
		for (std::uint32_t y = 0; y < faceSize; ++y) {
			for (std::uint32_t x = 0; x < faceSize; ++x) {
				const std::size_t sourceIndex = std::size_t(row * faceSize + y) * dimensions.width
					+ (column * faceSize + x);
				const Euph::Media::Image::PixelRGBA_U8& pixel = source[sourceIndex];
				const std::size_t destinationIndex = std::size_t(y) * rowBytes + std::size_t(x) * 4u;
				destination[destinationIndex + 0] = pixel.r;
				destination[destinationIndex + 1] = pixel.g;
				destination[destinationIndex + 2] = pixel.b;
				destination[destinationIndex + 3] = pixel.a;
			}
		}
	};
	// Standard horizontal-cross layout: -X, +Z, +X, -Z along the middle row; +Y above +Z and
	// -Y below it.
	struct FaceSpec {
		Kld::TextureCubeFace target;
		std::uint32_t column;
		std::uint32_t row;
	};
	const std::array<FaceSpec, 6> faces { {
		{ Kld::TextureCubeFace::PositiveX, 2u, 1u },
		{ Kld::TextureCubeFace::NegativeX, 0u, 1u },
		{ Kld::TextureCubeFace::PositiveY, 1u, 0u },
		{ Kld::TextureCubeFace::NegativeY, 1u, 2u },
		{ Kld::TextureCubeFace::PositiveZ, 1u, 1u },
		{ Kld::TextureCubeFace::NegativeZ, 3u, 1u },
	} };
	for (std::size_t index = 0; index < faces.size(); ++index) {
		copyFace(index, faces[index].column, faces[index].row);
	}
	std::uint8_t mipLevels = 1;
	for (std::uint32_t extent = faceSize; extent > 1u; extent /= 2u) {
		++mipLevels;
	}
	Lotte::CommandBuffer& commands = context_->resources().commands();
	skyCube_ = Lotte::KldOopDetail::createTextureCube(commands, Kld::TextureFormat::RGBA8U,
		mipLevels, false, static_cast<std::uint16_t>(faceSize));
	for (std::size_t index = 0; index < faces.size(); ++index) {
		skyCube_.updateCubeFace(faces[index].target, Kld::TextureFormat::RGBA8U, 0,
			0, 0, static_cast<std::uint16_t>(faceSize), static_cast<std::uint16_t>(faceSize),
			skyFaceData_[index].data());
	}
	skyCube_.generateMipmaps();
	Sandbox::log("Skybox: loaded %s (%ux%u faces, %u mip level(s))", path.c_str(),
		faceSize, faceSize, mipLevels);
	recordEnvironmentIbl();
}

void GltfSceneView::recordEnvironmentIbl()
{
	// The sky faces are uploaded as a `TextureCube`; the GPU prefilter writes the irradiance and
	// GGX-prefiltered radiance as six-layer `Texture2DArray`s and the split-sum BRDF LUT as a
	// 2D target. The forward shader samples those arrays with the shared cubemap face mapping.
	if (skyCube_.id() == 0 || context_ == nullptr) {
		return;
	}
	Lotte::Gfx::IblPrefilterSettings settings;
	settings.irradianceSamples = 32u;
	settings.prefilterSamples = 32u;
	settings.brdfSamples = 64u;
	Lotte::Gfx::IblPrefilterPass pass =
		Lotte::Gfx::IblPrefilterPass::create(context_->resources(), settings);
	if (!pass.isValid()) {
		environmentIbl_ = false;
		return;
	}
	pass.record(skyCube_.id());
	environmentMips_ = pass.prefilteredMipCount();
	environmentIbl_ = true;
	iblPrefilter_.emplace(std::move(pass));
	Sandbox::log("IBL (GPU): irradiance %u, prefiltered %ux%u with %u mip(s), BRDF LUT %u",
		settings.irradianceSize, settings.prefilterBaseSize, settings.prefilterBaseSize,
		settings.prefilterLevelCount, settings.brdfSize);
}

void GltfSceneView::buildClusterMap()
{
	// The GPU compute producer and the CPU reference share the same 16 x 8 x 24 grid. The GPU
	// path is preferred; the packed RGBA8 map remains a fallback for a scene whose compute
	// pipeline could not be created.
	lights_.clusterGrid = glm::uvec4(0u);
	lights_.clusterViewport = glm::fvec4(0.0f);
	lights_.clusterSliceDepth = glm::fvec4(0.0f);
	if (lights_.count.x == 0) {
		configureForwardPasses([](Lotte::Gfx::ForwardPass& pass) {
			pass.setClusterTexture(0);
			pass.setClusterBuffers(0, 0);
		});
		return;
	}
	const float flipY = context_->resources().conventions().yDown() ? 1.0f : 0.0f;

	Lotte::Gfx::ClusterGrid grid;
	grid.x = 16;
	grid.y = 8;
	grid.z = 24;
	grid.depthRange = Elv::Util::ClipDepthRange::ZeroToOne;
	// Logarithmic depth slices: the projection's planes drive the distribution, so the slices sit
	// where the light ranges and the near field are instead of clustering on the near plane.
	grid.slices = Lotte::Gfx::ClusterSliceDistribution::Logarithmic;
	grid.nearPlane = nearPlane_;
	grid.farPlane = farPlane_;
	lights_.clusterSliceDepth = glm::fvec4(nearPlane_, farPlane_, 1.0f, 0.0f);
	std::vector<Lotte::Gfx::LightBounds> bounds;
	bounds.reserve(lights_.count.x);
	for (std::uint32_t light = 0; light < lights_.count.x; ++light) {
		const glm::vec4 positionRange = lights_.positionRange[light];
		const float range = lights_.colourIntensity[light].w > 0.0f
			? lights_.colourIntensity[light].w : 8.0f;
		// A small margin makes the cull conservative against floating-point rounding in the
		// clip-space projection; the shader still applies the exact range falloff.
		const float extent = range * 1.05f + 0.05f;
		Lotte::Gfx::LightBounds box;
		box.minimum = glm::vec3(positionRange) - glm::vec3(extent);
		box.maximum = glm::vec3(positionRange) + glm::vec3(extent);
		bounds.push_back(box);
	}
	if (clusterPass_.isValid() && clusterPass_.countsBuffer() != 0) {
		std::vector<Lotte::Gfx::ClusterLightBox> boxes;
		boxes.reserve(bounds.size());
		for (const Lotte::Gfx::LightBounds& box : bounds) {
			Lotte::Gfx::ClusterLightBox gpuBox;
			gpuBox.minimum = glm::fvec4(box.minimum, 0.0f);
			gpuBox.maximum = glm::fvec4(box.maximum, 0.0f);
			boxes.push_back(gpuBox);
		}
		Lotte::Gfx::ClusterComputeSettings settings;
		settings.viewProjection = frame_.viewProjection;
		settings.grid = glm::uvec4(grid.x, grid.y, grid.z, clusterPass_.capacity());
		settings.lightCount = lights_.count.x;
		settings.depthZeroToOne = 1;
		settings.logarithmicSlices = 1;
		settings.slicePlanes = glm::fvec4(grid.nearPlane, grid.farPlane, 0.0f, 0.0f);
		clusterPass_.record(context_->resources().commands(), settings, boxes);
		lights_.clusterGrid = glm::uvec4(grid.x, grid.y, grid.z, 2u);
		lights_.clusterViewport = glm::fvec4(float(target_.width()), float(target_.height()),
			float(clusterPass_.capacity()), flipY);
		configureForwardPasses([this](Lotte::Gfx::ForwardPass& pass) {
			pass.setClusterTexture(0);
			pass.setClusterBuffers(clusterPass_.countsBuffer(), clusterPass_.indicesBuffer());
		});
		return;
	}
	if (!clusterMap_.isValid()) {
		configureForwardPasses([](Lotte::Gfx::ForwardPass& pass) {
			pass.setClusterTexture(0);
			pass.setClusterBuffers(0, 0);
		});
		return;
	}

	const Lotte::Gfx::ClusterLightLists lists = Lotte::Gfx::assignLightsToClusters(
		grid, bounds, frame_.viewProjection, 3);
	if (lists.totalDropped() != 0u) {
		// The CPU RGBA8 map only stores three indices. If any cell overflowed, drawing with
		// that truncated list would silently cull a light; fall back to the bounded array,
		// which evaluates every light and is conservative.
		configureForwardPasses([](Lotte::Gfx::ForwardPass& pass) {
			pass.setClusterTexture(0);
			pass.setClusterBuffers(0, 0);
		});
		return;
	}
	const std::uint16_t mapWidth = clusterMap_.width();
	const std::uint16_t mapHeight = clusterMap_.height();
	std::uint8_t* pixels = clusterMap_.pixels();
	if (pixels == nullptr || mapWidth < grid.x || mapHeight < grid.y * grid.z) {
		configureForwardPasses([](Lotte::Gfx::ForwardPass& pass) {
			pass.setClusterTexture(0);
			pass.setClusterBuffers(0, 0);
		});
		return;
	}
	std::fill(pixels, pixels + std::size_t(mapWidth) * mapHeight * 4u, std::uint8_t(0));
	for (std::uint32_t z = 0; z < grid.z; ++z) {
		for (std::uint32_t y = 0; y < grid.y; ++y) {
			for (std::uint32_t x = 0; x < grid.x; ++x) {
				const std::size_t cluster = (std::size_t(z) * grid.y + y) * grid.x + x;
				const std::span<const std::uint32_t> indices = lists.lights(cluster);
				std::uint8_t* texel = pixels + (std::size_t(y + z * grid.y) * mapWidth + x) * 4u;
				texel[0] = indices.size() > 0 ? std::uint8_t(indices[0]) : 0;
				texel[1] = indices.size() > 1 ? std::uint8_t(indices[1]) : 0;
				texel[2] = indices.size() > 2 ? std::uint8_t(indices[2]) : 0;
				texel[3] = std::uint8_t(std::min<std::size_t>(indices.size(), 3u));
			}
		}
	}
	clusterMap_.markAllDirty();
	clusterMap_.recordUpdate();
	lights_.clusterGrid = glm::uvec4(grid.x, grid.y, grid.z, 1u);
	lights_.clusterViewport = glm::fvec4(float(target_.width()), float(target_.height()),
		3.0f, flipY);
	configureForwardPasses([this](Lotte::Gfx::ForwardPass& pass) {
		pass.setClusterTexture(clusterMap_.handle());
		pass.setClusterBuffers(0, 0);
	});
}

void GltfSceneView::buildFrameGraph()
{
	frameGraph_.reset();
	const std::uint32_t width = target_.width();
	const std::uint32_t height = target_.height();
	const std::uint32_t sceneBytes = width * height * 8u;
	const std::uint32_t outputBytes = width * height * 4u;
	const std::uint32_t shadowTile = cascadeShadowAtlas_.isValid()
		? std::uint32_t(cascadeShadowAtlas_.tileSize()) : 1024u;
	const std::uint32_t shadowBytes = shadowTile * shadowTile * 8u
		* Lotte::Gfx::CascadeShadowAtlasColumns * Lotte::Gfx::CascadeShadowAtlasRows;

	Lotte::Gfx::FrameGraphResourceDesc shadow;
	shadow.name = "shadow-atlas";
	shadow.kind = Lotte::Gfx::FrameGraphResourceKind::RenderTarget;
	shadow.bytes = shadowBytes;
	const auto shadowId = frameGraph_.declareResource(shadow);

	Lotte::Gfx::FrameGraphResourceDesc scene;
	scene.name = "scene-hdr";
	scene.kind = Lotte::Gfx::FrameGraphResourceKind::RenderTarget;
	scene.bytes = sceneBytes;
	const auto sceneId = frameGraph_.declareResource(scene);

	Lotte::Gfx::FrameGraphResourceDesc output;
	output.name = "present";
	output.kind = Lotte::Gfx::FrameGraphResourceKind::RenderTarget;
	output.bytes = outputBytes;
	output.external = true;
	const auto outputId = frameGraph_.declareResource(output);

	Lotte::Gfx::FrameGraphPassDesc shadowPass;
	shadowPass.name = "shadow";
	shadowPass.writes = { shadowId };
	frameGraph_.addPass(shadowPass);

	Lotte::Gfx::FrameGraphPassDesc scenePass;
	scenePass.name = "scene";
	scenePass.reads = { shadowId };
	scenePass.writes = { sceneId };
	frameGraph_.addPass(scenePass);

	Lotte::Gfx::FrameGraphPassDesc postPass;
	postPass.name = "post";
	postPass.reads = { sceneId };
	postPass.writes = { outputId };
	postPass.sideEffects = true;
	frameGraph_.addPass(postPass);

	if (!frameGraph_.compile()) {
		std::string message = "the frame graph could not be compiled";
		for (const std::string& reason : frameGraph_.errors())
			message += "; " + reason;
		fail(std::move(message));
	}
}

void GltfSceneView::installWboitEmit()
{
	if (!wboit_ || !hdr_ || !hdr_->wboit().isValid())
		return;
	// The WBOIT emit stage reuses `lambert.vert` for the world-space transform and adds the
	// accumulate fragment over the same vertex layout as the forward pipeline: the single-layer
	// variant writes two attachments (colour/revealage and the weight sum), the layered one a third
	// for the depth moment.
	const Lotte::Gfx::VertexLayout layout = sceneLayout();
	const Lotte::Gfx::EmbeddedShader& vertex = Lotte::Gfx::embeddedShader("lambert.vert");
	const std::span<const Kld::AttributeDescriptor> attributes = layout.attributes();
	const auto wboitPipeline = [&](const Lotte::Gfx::EmbeddedShader& fragmentStage) {
		return Lotte::Gfx::Pipeline(
			{ Lotte::Gfx::ShaderBinary(vertex.stage, vertex.wordSpan()),
			  Lotte::Gfx::ShaderBinary(fragmentStage.stage, fragmentStage.wordSpan()) },
			std::vector<Kld::AttributeDescriptor>(attributes.begin(), attributes.end()),
			layout.stride());
	};
	hdr_->wboit().setEmitPipeline(wboitPipeline(Lotte::Gfx::embeddedShader(
		hdr_->wboit().layerCount() > 1 ? "wboit_accumulate_layered.frag" : "wboit_accumulate.frag")));
}

void GltfSceneView::createDeferredResources()
{
	deferredPass_.reset();
	deferredWboit_.reset();
	deferredLitImage_ = 0u;
	if (!deferredEnabled_ || !context_ || target_.width() == 0 || target_.height() == 0)
		return;
	deferredPass_ = std::make_unique<Lotte::Gfx::DeferredPass>(
		Lotte::Gfx::DeferredPass::create(context_->resources(), target_.width(), target_.height()));
	if (!deferredPass_->isValid()) {
		fail("the deferred G-buffer/lighting pass could not be created");
		return;
	}
	if (!wboit_)
		return;
	deferredWboit_ = std::make_unique<Lotte::Gfx::WboitPass>(
		Lotte::Gfx::WboitPass::create(context_->resources(), target_.width(), target_.height(),
			context_->resources().conventions(), wboitLayers_, deferredPass_->depthImageHandle()));
	if (deferredWboit_->isValid()) {
		const Lotte::Gfx::VertexLayout layout = sceneLayout();
		const Lotte::Gfx::EmbeddedShader& vertex = Lotte::Gfx::embeddedShader("lambert.vert");
		const Lotte::Gfx::EmbeddedShader& fragmentStage = Lotte::Gfx::embeddedShader(
			deferredWboit_->layerCount() > 1 ? "wboit_accumulate_layered.frag" : "wboit_accumulate.frag");
		const std::span<const Kld::AttributeDescriptor> attributes = layout.attributes();
		deferredWboit_->setEmitPipeline(Lotte::Gfx::Pipeline(
			{ Lotte::Gfx::ShaderBinary(vertex.stage, vertex.wordSpan()),
			  Lotte::Gfx::ShaderBinary(fragmentStage.stage, fragmentStage.wordSpan()) },
			std::vector<Kld::AttributeDescriptor>(attributes.begin(), attributes.end()),
			layout.stride()));
	}
}

void GltfSceneView::installOutlineMask()
{
	if (!hdr_ || !hdr_->outline().isValid())
		return;
	// The mask stage reuses the scene vertex stages (world-space `lambert.vert` and the instanced
	// sibling) over the same layout as the forward pipeline, with `outline.frag` writing a
	// constant coverage value.
	const Lotte::Gfx::VertexLayout layout = sceneLayout();
	const Lotte::Gfx::EmbeddedShader& vertex = Lotte::Gfx::embeddedShader("lambert.vert");
	const Lotte::Gfx::EmbeddedShader& instancedVertex =
		Lotte::Gfx::embeddedShader("lambert_instanced.vert");
	const Lotte::Gfx::EmbeddedShader& fragment = Lotte::Gfx::embeddedShader("outline.frag");
	const std::span<const Kld::AttributeDescriptor> attributes = layout.attributes();
	const auto outlinePipeline = [&](const Lotte::Gfx::EmbeddedShader& vertexStage) {
		return Lotte::Gfx::Pipeline(
			{ Lotte::Gfx::ShaderBinary(vertexStage.stage, vertexStage.wordSpan()),
			  Lotte::Gfx::ShaderBinary(fragment.stage, fragment.wordSpan()) },
			std::vector<Kld::AttributeDescriptor>(attributes.begin(), attributes.end()),
			layout.stride());
	};
	hdr_->outline().setMaskPipelines(outlinePipeline(vertex), outlinePipeline(instancedVertex));
}

void GltfSceneView::resize(glm::uvec2 targetSize)
{
	if (targetSize.x == 0 || targetSize.y == 0 || !context_)
		return;
	Lotte::Gfx::RenderTargetDescription description = target_.description();
	description.width = static_cast<std::uint16_t>(targetSize.x);
	description.height = static_cast<std::uint16_t>(targetSize.y);
	target_ = Lotte::Gfx::RenderTarget::create(context_->resources(), description);
	if (!target_.isValid())
		fail("the resized render target could not be created");
	staticShadowsDirty_ = true;
	Lotte::Gfx::HdrChainDescription hdrDescription;
	hdrDescription.width = static_cast<std::uint16_t>(targetSize.x);
	hdrDescription.height = static_cast<std::uint16_t>(targetSize.y);
	hdrDescription.antialias = antialias_;
	hdrDescription.taa.enabled = taa_;
	hdrDescription.aoEnabled = true;
	hdrDescription.aoHalfResolution = true;
	hdrDescription.transmissionEnabled = true;
	hdrDescription.depthHierarchyEnabled = true;
	// `bAutoExposure`: the histogram and adapt passes run over the pre-bloom colour and the
	// grading pass multiplies the derived exposure in; the 1x1 state is read back below.
	hdrDescription.autoExposure.enabled = autoExposure_;
	hdrDescription.ao.radius = 180.0f;
	hdrDescription.ao.intensity = 2.5f;
	hdrDescription.ao.bias = aoBias_;
	hdrDescription.ao.worldRadius = aoWorldRadius_;
	hdrDescription.ao.sampleCount = 16;
	hdrDescription.ao.variant = ssaoVariant_;
	if (hdr_) {
		hdrDescription.wboitEnabled = wboit_ && !deferredEnabled_;
		hdrDescription.wboitLayers = hdr_->description().wboitLayers;
		hdrDescription.outlineEnabled = !deferredEnabled_;
		hdrDescription.outline = hdr_->description().outline;
		hdrDescription.dofEnabled = hdr_->description().dofEnabled;
		hdrDescription.motionBlurEnabled = hdr_->description().motionBlurEnabled;
		hdrDescription.motionBlur = hdr_->description().motionBlur;
		hdrDescription.autoExposure = hdr_->description().autoExposure;
		hdrDescription.lensFlareEnabled = hdr_->description().lensFlareEnabled;
		hdrDescription.lensFlare = hdr_->description().lensFlare;
		hdrDescription.screenSpaceDisplacement = hdr_->description().screenSpaceDisplacement;
	} else {
		hdrDescription.wboitEnabled = wboit_ && !deferredEnabled_;
		hdrDescription.wboitLayers = wboitLayers_;
		hdrDescription.outlineEnabled = !deferredEnabled_;
	}
	hdr_ = std::make_unique<Lotte::Gfx::HdrChain>(
		Lotte::Gfx::HdrChain::create(context_->resources(), hdrDescription));
	if (!hdr_ || !hdr_->isValid())
		fail("the resized HDR chain could not be created");
	// The new chain owns fresh passes; their pipelines have to be installed again.
	installWboitEmit();
	installOutlineMask();
	createDeferredResources();
	outlineMaskPopulated_ = false;
	if (hdr_) {
		const bool ssdEnabled = hdr_->description().screenSpaceDisplacement.enabled;
		configureForwardPasses([ssdEnabled](Lotte::Gfx::ForwardPass& pass) {
			pass.setScreenSpaceDisplacementEnabled(ssdEnabled);
		});
	}
	if (hiZConsumer_)
		hiZConsumer_->clearVerdicts();
	previousOcclusionPoseValid_ = false;
	buildFrameGraph();
	++revision_;
}

GltfSceneView::PickResult GltfSceneView::pick(glm::fvec2 pixel, glm::fvec2 viewport) const
{
	PickResult result;
	if (!context_ || !camera_ || !progress_.ready || viewport.x <= 0.0f || viewport.y <= 0.0f)
		return result;
	Lotte::Gfx::Camera camera(context_->resources().conventions());
	const glm::fvec3 eye = camera_->position;
	camera.lookAt(eye, eye + camera_->forward(), camera_->up());
	camera.setPerspective(camera_->fovY, viewport.x / viewport.y, nearPlane_, farPlane_);
	const Lotte::Gfx::Ray cameraRay = camera.rayThroughPixel(pixel, viewport);
	const Elv::Util::Ray ray { cameraRay.origin, cameraRay.direction };
	float nearest = std::numeric_limits<float>::infinity();
	for (const NodeRecord& node : sceneNodes_) {
		for (const NodeRecord::Item& reference : node.items) {
			if (reference.draw >= draws_.size())
				continue;
			const MaterialDraw& draw = *draws_[reference.draw];
			if (reference.item >= draw.items.size())
				continue;
			const DrawItem& item = draw.items[reference.item];
			const Elv::Util::RayHit hit = Elv::Util::intersect(ray, item.bounds, nearest);
			if (!hit.hit || hit.distance >= nearest)
				continue;
			nearest = hit.distance;
			result.hit = true;
			result.node = node.transform ? node.transform->name() : std::string {};
			result.material = draw.name;
			result.primitive = item.primitive;
			result.point = hit.point;
			result.distance = hit.distance;
			result.draw = reference.draw;
			result.item = reference.item;
		}
	}
	return result;
}

GltfSceneView::PickResult GltfSceneView::select(glm::fvec2 pixel, glm::fvec2 viewport)
{
	const PickResult result = pick(pixel, viewport);
	if (result.hit) {
		selectedDraw_ = result.draw;
		selectedItem_ = result.item;
	} else {
		clearSelection();
	}
	return result;
}

void GltfSceneView::clearSelection() noexcept
{
	selectedDraw_ = kNoSelection;
	selectedItem_ = kNoSelection;
}

void GltfSceneView::setProfilingEnabled(bool enabled) noexcept
{
	profileEnabled_ = enabled;
	if (!enabled) {
		if (hdr_) {
			hdr_->setTimestampPool(0u, 0u);
		}
		profShadowMs_ = 0.0;
		profPrepMs_ = 0.0;
		profPrepassMs_ = 0.0;
		profForwardMs_ = 0.0;
		profPostMs_ = 0.0;
		profHostRecordMs_ = 0.0;
		profEndFrameMs_ = 0.0;
		profFrameDeltaMs_ = 0.0;
		profCpuSamples_ = 0u;
		profHostSamples_ = 0u;
	}
}

void GltfSceneView::recordHostTimings(double sceneRecordMs, double endFrameMs,
	double frameDeltaMs) noexcept
{
	if (!profileEnabled_) {
		return;
	}
	profHostRecordMs_ += sceneRecordMs;
	profEndFrameMs_ += endFrameMs;
	profFrameDeltaMs_ += frameDeltaMs;
	++profHostSamples_;
}

void GltfSceneView::onProfileQueryResults(const std::uint64_t* values, std::uint32_t count,
	void* userData)
{
	if (values == nullptr || userData == nullptr) {
		return;
	}
	auto* self = static_cast<GltfSceneView*>(userData);
	const std::uint32_t copyCount = std::min<std::uint32_t>(count, kProfileQueryCount);
	for (std::uint32_t i = 0u; i < copyCount; ++i) {
		self->lastGpuTicks_[i] = values[i];
	}
	self->lastGpuTicksValid_ = (copyCount == kProfileQueryCount);
}

void GltfSceneView::render()
{
	if (!isValid() || !progress_.ready)
		return;
	using ProfClock = std::chrono::steady_clock;
	const auto msBetween = [](ProfClock::time_point a, ProfClock::time_point b) noexcept {
		return std::chrono::duration<double, std::milli>(b - a).count();
	};
	Kld::HandleId activeProfilePool = 0u;
	if (profileEnabled_) {
		if (!profilePoolsReady_ && context_->device() != nullptr) {
			const Kld::HalCapabilities& caps = context_->device()->capabilities();
			profileQueriesSupported_ = caps.supportsQueries && caps.timestampPeriodNs > 0.0f;
			profileTimestampPeriodNs_ = caps.timestampPeriodNs;
			if (profileQueriesSupported_) {
				for (Lotte::QueryPool& pool : profilePools_) {
					pool = Lotte::KldOopDetail::createQueryPool(context_->resources().commands(),
						Kld::QueryType::Timestamp, kProfileQueryCount);
				}
			}
			profilePoolsReady_ = true;
		}
		if (profileFrameCount_ > 0u && (profileFrameCount_ % 60u) == 0u) {
			if (profileQueriesSupported_) {
				const std::size_t readSlot = static_cast<std::size_t>((profileFrameCount_ - 2u) % 3u);
				if (profilePoolWritten_[readSlot] && profilePools_[readSlot].id() != 0u) {
					context_->resources().commands().push({ Kld::Opcode::ReadQueryResults,
						{ .opReadQueryResults = { profilePools_[readSlot].id(), 0u, kProfileQueryCount,
												  &GltfSceneView::onProfileQueryResults, this } } });
				}
			}
			const double cpuN = profCpuSamples_ > 0u ? double(profCpuSamples_) : 1.0;
			const double hostN = profHostSamples_ > 0u ? double(profHostSamples_) : 1.0;
			const double avgDelta = profHostSamples_ > 0u ? (profFrameDeltaMs_ / hostN) : 0.0;
			const double fps = avgDelta > 1e-4 ? (1000.0 / avgDelta) : 0.0;
			const std::string_view backend = context_->rendererName();
			Sandbox::log("Profile [%.*s%s%s %ux%u | %.1f FPS (%.2f ms) | tris=%u | draws: sh=%zu pre=%zu opq=%zu(core=%zu) trn=%zu(core=%zu) graphArch=%zu]",
				int(backend.size()), backend.data(), deferredEnabled_ ? " (Deferred)" : "",
				graphMaterialsEnabled_ ? " (Graph)" : "",
				unsigned(target_.width()), unsigned(target_.height()),
				fps, avgDelta, triangles_, profShadowDraws_, profPrepassDraws_,
				profOpaqueDraws_, profCoreOpaqueDraws_, profTranspDraws_, profCoreTranspDraws_,
				graphArchetypes_.size());
			Sandbox::log("  CPU (avg ms): shadow=%.2f prep=%.2f prepass=%.2f forward=%.2f post=%.2f | record=%.2f endFrame=%.2f",
				profShadowMs_ / cpuN, profPrepMs_ / cpuN, profPrepassMs_ / cpuN,
				profForwardMs_ / cpuN, profPostMs_ / cpuN,
				profHostRecordMs_ / hostN, profEndFrameMs_ / hostN);
			if (lastGpuTicksValid_ && profileTimestampPeriodNs_ > 0.0f) {
				const auto dtMs = [&](std::size_t a, std::size_t b) noexcept {
					const std::uint64_t t0 = lastGpuTicks_[a];
					const std::uint64_t t1 = lastGpuTicks_[b];
					return t1 >= t0
						? Kld::timestampTicksToNanoseconds(t1 - t0, profileTimestampPeriodNs_) * 1e-6
						: 0.0;
				};
				Sandbox::log("  GPU (ms): total=%.2f | shadow=%.2f cluster=%.2f clear=%.2f sky=%.2f prepass=%.2f opaque=%.2f hiZ=%.2f transp=%.2f ssao=%.2f preBloom=%.2f bloom=%.2f gradeAA=%.2f",
					dtMs(0, 13), dtMs(0, 1), dtMs(1, 2), dtMs(2, 3), dtMs(3, 4),
					dtMs(4, 5), dtMs(5, 6), dtMs(6, 7), dtMs(7, 8), dtMs(8, 9),
					dtMs(9, 10), dtMs(10, 11), dtMs(11, 12));
			}
			profShadowMs_ = 0.0;
			profPrepMs_ = 0.0;
			profPrepassMs_ = 0.0;
			profForwardMs_ = 0.0;
			profPostMs_ = 0.0;
			profHostRecordMs_ = 0.0;
			profEndFrameMs_ = 0.0;
			profFrameDeltaMs_ = 0.0;
			profCpuSamples_ = 0u;
			profHostSamples_ = 0u;
		}
		if (profileQueriesSupported_) {
			const std::size_t slot = static_cast<std::size_t>(profileFrameCount_ % 3u);
			activeProfilePool = profilePools_[slot].id();
			if (activeProfilePool != 0u) {
				profilePools_[slot].reset(0u, kProfileQueryCount);
				profilePools_[slot].writeTimestamp(0u, Kld::PIPELINE_STAGE_BOTTOM_OF_PIPE);
				profilePoolWritten_[slot] = true;
			}
		}
		hdr_->setTimestampPool(activeProfilePool, 9u);
	} else {
		hdr_->setTimestampPool(0u, 0u);
	}
	const auto writeProfStamp = [&](std::uint32_t query) {
		if (activeProfilePool != 0u) {
			context_->resources().commands().push({ Kld::Opcode::WriteTimestamp,
				{ .opWriteTimestamp = { activeProfilePool, query,
										Kld::PIPELINE_STAGE_BOTTOM_OF_PIPE } } });
		}
	};
	if (proceduralReady_) {
		Lotte::CommandBuffer& commands = context_->resources().commands();
		if (proceduralTerrain_) {
			terrainPass_.record(commands, terrainParams_, terrainElevation_);
			proceduralTextures_.recordPack(commands, terrainPass_.outputBuffer());
		} else {
			proceduralPass_.record(commands, proceduralParams_);
			proceduralTextures_.recordPack(commands, proceduralPass_.outputBuffer());
		}
	}
	Lotte::Gfx::Camera camera(context_->resources().conventions());
	const glm::fvec3 eye = camera_->position;
	camera.lookAt(eye, eye + camera_->forward(), camera_->up());
	const float aspect = float(target_.width()) / float(target_.height() > 0 ? target_.height() : 1);
	camera.setPerspective(camera_->fovY, aspect, nearPlane_, farPlane_);
	const glm::mat4 unjitteredCanonicalViewProjection = camera.canonicalViewProjection();
	if (taa_) {
		const glm::fvec2 jitter = Lotte::Gfx::haltonJitter(animFrame_, 8u);
		camera.setProjectionJitterPixels(jitter,
			glm::fvec2(float(target_.width()), float(target_.height())));
	}
	frame_.viewProjection = camera.viewProjection();
	// The screen-space passes (skybox, SSAO, transmission, fog, TAA, SSR) unproject the depth
	// buffer into canonical (+y up) clip space, so they take the canonical view-projection, never
	// the backend-mirrored `frame_.viewProjection` - a mirrored matrix flips them on Vulkan.
	const glm::mat4 canonicalViewProjection = camera.canonicalViewProjection();
	frame_.cameraPosition = glm::fvec4(eye, 0.0f);
	// Hashed alpha: with TAA on, the screen-space per-frame hash is the one the resolve
	// converges; without it the object-space two-scale hash is used, which needs no history - the
	// pattern belongs to the mesh, so it neither shimmers nor moves with the camera.
	constexpr float kHashedAlphaCellSize = 0.02f;
	frame_.alphaTestParameters = hashedAlpha_
		? glm::fvec4(1.0f, float(animFrame_ % 64u), taa_ ? 0.0f : 1.0f, kHashedAlphaCellSize)
		: glm::fvec4(0.0f);
	grade_.grainFrame = animFrame_++;
	if (skyCube_.id() != 0) {
		configureForwardPasses([this](Lotte::Gfx::ForwardPass& pass) {
			pass.setEnvironmentTexture(skyCube_.id());
		});
		if (environmentIbl_ && iblPrefilter_) {
			// The GPU-preprocessed set: the six-layer irradiance array, the prefiltered radiance
			// array with one mip per roughness and the BRDF LUT; `x = 2` selects it and `w` is the
			// last roughness mip (`environmentSample` maps roughness to the mip chain).
			configureForwardPasses([this](Lotte::Gfx::ForwardPass& pass) {
				pass.setEnvironmentIbl(iblPrefilter_->irradianceTexture(),
					iblPrefilter_->prefilteredTexture(), iblPrefilter_->brdfLutTexture());
			});
			frame_.environmentParameters = glm::fvec4(2.0f, environmentIntensity_, 0.0f,
				float(environmentMips_ - 1u));
		} else {
			// Mip 6 of the 512 cube (~8 px per face) is a cheap diffuse irradiance proxy;
			// specular samples the same chain at roughness * 9. The intensity (0.3) keeps the
			// sky ambient well below the direct sun so the shadowed side aisles read as shade.
			frame_.environmentParameters = glm::fvec4(1.0f, environmentIntensity_, 6.0f, 9.0f);
		}
	} else {
		configureForwardPasses([](Lotte::Gfx::ForwardPass& pass) {
			pass.setEnvironmentTexture(0);
			pass.setEnvironmentIbl(0, 0, 0);
		});
		frame_.environmentParameters = glm::fvec4(0.0f, 1.0f, 6.0f, 9.0f);
	}
	if (probesEnabled_ && probePass_) {
		frame_.probeBoundsMin = glm::fvec4(probeBoundsMin_, 1.0f);
		frame_.probeBoundsMax = glm::fvec4(probeBoundsMax_, 0.0f);
		frame_.probeCounts = glm::fvec4(probeCounts_, 0.0f);
	}

	// Three camera-following, texel-snapped cascades share one depth atlas tile per cascade. The
	// shader selects by view distance; the split distances travel in `shadowCascadeSplits`.
	Lotte::Gfx::CascadeView cascadeView;
	cascadeView.view = camera.viewMatrix();
	cascadeView.fovYRadians = camera_->fovY;
	cascadeView.aspect = aspect;
	cascadeView.nearPlane = nearPlane_;
	cascadeView.farPlane = cascadeFarPlane_;
	Lotte::Gfx::CascadeSettings cascadeSettings;
	// Sponza needs three camera-following cascades for its long corridor; an isolated Sample
	// Asset fits comfortably in one box covering the whole auto-framed view.
	cascadeSettings.count = sponza_ ? 3 : 1;
	cascadeSettings.resolution = cascadeShadowAtlas_.isValid()
		? cascadeShadowAtlas_.tileSize() : shadowTierSettings(shadowQuality_).resolution;
	// The default 0.25-world quantum is several texels at the Low/Medium atlas sizes and makes the
	// light box scale jump as the view rotates; a finer quantum keeps the box stable while moving.
	cascadeSettings.radiusQuantum = 0.05f;
	const std::vector<Lotte::Gfx::Cascade> cascades =
		Lotte::Gfx::computeCascades(cascadeView, glm::vec3(frame_.lightDirection),
			cascadeSettings);
	frame_.shadowCascadeSplits = glm::fvec4(1.0e9f, 1.0e9f, 1.0f, 0.0f);
	for (std::size_t index = 0; index < shadowMaps_.size() && index < cascades.size(); ++index) {
		const Lotte::Gfx::Cascade& cascade = cascades[index];
		Lotte::Gfx::DirectionalShadowMapDescription shadow;
		Lotte::Gfx::applyShadowTier(shadow, shadowQuality_);
		shadow.filterMode = shadowFilter_;
		shadow.resolution = cascadeSettings.resolution;
		shadow.lightDirection = glm::vec3(frame_.lightDirection);
		shadow.centre = cascade.lightSpaceOrigin;
		shadow.radius = 0.5f * cascade.texelWorldSize * float(cascadeSettings.resolution);
		shadow.distance = shadow.radius * 2.0f;
		shadow.nearPlane = 0.1f;
		shadow.farPlane = shadow.radius * 4.0f;
		shadowMaps_[index].configureCamera(shadow);
		shadowMaps_[index].applyTo(frame_, static_cast<std::uint32_t>(index));
		if (index < 2)
			frame_.shadowCascadeSplits[index] = cascade.farDistance;
	}
	frame_.shadowCascadeSplits.z = float(cascades.size());
	frame_.shadowCascadeSplits.w = cascades.size() > 1 ? 0.1f : 0.0f;
	if (cascadeShadowAtlas_.isValid())
		cascadeShadowAtlas_.applyTo(frame_);
	frame_.spotShadowArrayParameters.fill(glm::fvec4(0.0f));
	frame_.pointShadowArrayParameters.fill(glm::fvec4(0.0f));
	if (spotShadowArray_.isValid()) {
		spotShadowArray_.applyTo(frame_);
		configureForwardPasses([this](Lotte::Gfx::ForwardPass& pass) {
			pass.setSpotShadowTexture(spotShadowTarget_.isValid()
				? spotShadowTarget_.depthImage().id() : Kld::HandleId{ 0 });
		});
	} else {
		frame_.spotShadowParameters = glm::fvec4(0.0f);
		configureForwardPasses([](Lotte::Gfx::ForwardPass& pass) { pass.setSpotShadowTexture(0); });
	}
	if (pointShadowArray_.isValid()) {
		pointShadowArray_.applyTo(frame_);
		configureForwardPasses([this](Lotte::Gfx::ForwardPass& pass) {
			pass.setPointShadowAtlas(pointShadowAtlas_.isValid()
				? pointShadowAtlas_.depthImage().id() : Kld::HandleId{ 0 });
		});
	} else {
		frame_.pointShadowParameters = glm::fvec4(0.0f);
		configureForwardPasses([](Lotte::Gfx::ForwardPass& pass) { pass.setPointShadowAtlas(0); });
	}

	// A render pass is a state change, not a stack. The host restores depth/blend for the GUI after
	// the previous frame, so a 3D pass has to put its own state back explicitly; otherwise the
	// first scene frame inherits "depth off" from the menu and draws every material in submission
	// order.
	Lotte::CommandBuffer& commands = context_->resources().commands();
	Kld::OpSetDepthStencilState depthState {};
	depthState.depthTestEnabled = true;
	depthState.depthWriteEnabled = true;
	depthState.depthCompare = Kld::CompareOp::LessOrEqual;
	depthState.stencilTestEnabled = false;
	depthState.front.failOp = Kld::StencilOp::Keep;
	depthState.front.passOp = Kld::StencilOp::Keep;
	depthState.front.depthFailOp = Kld::StencilOp::Keep;
	depthState.front.compareOp = Kld::CompareOp::AlwaysPass;
	depthState.front.compareMask = 0xFFu;
	depthState.front.writeMask = 0xFFu;
	depthState.back = depthState.front;
	commands.push({ Kld::Opcode::SetDepthStencilState,
		{ .opSetDepthStencilState = depthState } });
	Kld::OpSetBlendState blendState {};
	blendState.enabled = false;
	blendState.srcColor = Kld::BlendFactor::One;
	blendState.dstColor = Kld::BlendFactor::Zero;
	blendState.colorOp = Kld::BlendOp::Add;
	blendState.srcAlpha = Kld::BlendFactor::One;
	blendState.dstAlpha = Kld::BlendFactor::Zero;
	blendState.alphaOp = Kld::BlendOp::Add;
	blendState.colorWriteMask = std::uint8_t(Kld::COLOR_WRITE_ALL);
	blendState.alphaToCoverage = false;
	blendState.logicalOpEnabled = false;
	commands.push({ Kld::Opcode::SetBlendState, { .opSetBlendState = blendState } });
	// The scene pass is opaque; the GUI's own flush sets its blend state again afterwards.
	// The material draws below carry their own state in their pipeline
	// (`MaterialPipelineCache`), so there is no per-frame state cache to reset.

	// The graph and the drawing both use the camera frustum, so it is computed once.
	const Elv::Util::Frustum frustum = camera.frustum();
	// Animated nodes move their baked vertices, so the bounds captured at build time no longer
	// describe them; skip culling for those scenes rather than risk dropping an animated object.
	const bool animationsActive = animationManager_.size() != 0u
		|| !materialAnimations_.empty();
	const auto bindMorph = [&](auto& pass, const DrawItem& item) {
		if (!pass.morphing())
			return;
		if (item.uploadedMorph && item.uploadedMorph->isValid() && item.morphTargets) {
			item.uploadedMorph->recordUpdateWeights(commands, *item.morphTargets);
			pass.setMorphTargets(item.uploadedMorph.get(), item.vertexBase);
		} else {
			pass.clearMorphTargets();
		}
	};

	// The shadow pass clears each cascade target on its first caster, or explicitly when there is
	// none. One scene traversal per cascade keeps the culling code in one place.
	const auto recordShadow = [&] {
	const auto shadowCpuStart = profileEnabled_ ? ProfClock::now() : ProfClock::time_point {};
	if (!shadowPass_.isValid())
		return;
	const Kld::FrontFace shadowFrontFace = context_->resources().conventions().frontFace(
		Kld::FrontFace::CounterClockwise);
	// Respect per-material cull mode so closed single-sided geometry skips back-face rasterization
	// while double-sided curtains (`NoCulling`) remain two-sided. Disable colour writes for
	// hardware 2x depth-only rasterization.
	Kld::OpSetRasterizerState shadowRaster {};
	shadowRaster.cullMode = Kld::CullMode::NoCulling;
	shadowRaster.frontFace = shadowFrontFace;
	shadowRaster.polygonMode = Kld::PolygonMode::Fill;
	commands.push({ Kld::Opcode::SetRasterizerState,
		{ .opSetRasterizerState = shadowRaster } });
	Kld::OpSetDepthStencilState shadowDepth {};
	shadowDepth.depthTestEnabled = true;
	shadowDepth.depthWriteEnabled = true;
	shadowDepth.depthCompare = Kld::CompareOp::LessOrEqual;
	shadowDepth.stencilTestEnabled = false;
	commands.push({ Kld::Opcode::SetDepthStencilState,
		{ .opSetDepthStencilState = shadowDepth } });
	Kld::OpSetBlendState shadowBlend {};
	shadowBlend.enabled = false;
	shadowBlend.srcColor = Kld::BlendFactor::One;
	shadowBlend.dstColor = Kld::BlendFactor::Zero;
	shadowBlend.colorOp = Kld::BlendOp::Add;
	shadowBlend.srcAlpha = Kld::BlendFactor::One;
	shadowBlend.dstAlpha = Kld::BlendFactor::Zero;
	shadowBlend.alphaOp = Kld::BlendOp::Add;
	shadowBlend.colorWriteMask = 0u;
	commands.push({ Kld::Opcode::SetBlendState, { .opSetBlendState = shadowBlend } });

	const auto makeShadowDraw = [shadowFrontFace](const MaterialDraw& draw, const DrawItem& item,
												  const MeshView& mesh, bool instanced) {
		Lotte::Gfx::ShadowPass::BatchDraw bd;
		bd.mesh = mesh;
		bd.range = item.range;
		bd.cullMode = draw.state.cull;
		bd.frontFace = shadowFrontFace;
		if (instanced) {
			bd.instances = &item.instances;
		} else {
			bd.morph = item.uploadedMorph.get();
			bd.morphSet = item.morphTargets.get();
			bd.morphVertexBase = item.vertexBase;
		}
		return bd;
	};
	const auto sortShadowDraws = [](std::vector<Lotte::Gfx::ShadowPass::BatchDraw>& list) {
		std::sort(list.begin(), list.end(),
			[](const Lotte::Gfx::ShadowPass::BatchDraw& a,
			   const Lotte::Gfx::ShadowPass::BatchDraw& b) {
				const int ca = a.cullMode.has_value() ? static_cast<int>(*a.cullMode) : -1;
				const int cb = b.cullMode.has_value() ? static_cast<int>(*b.cullMode) : -1;
				if (ca != cb)
					return ca < cb;
				return a.mesh.vertexBuffer < b.mesh.vertexBuffer;
			});
	};

	const Lotte::Gfx::RenderTarget* cascadeAtlas = cascadeShadowAtlas_.target();
	if (cascadeAtlas != nullptr) {
		const bool canCacheCascades = progress_.ready && !animationsActive && !grassEnabled_;
		if (!canCacheCascades || staticShadowsDirty_) {
			cachedCascadeValid_.fill(false);
		}
		const std::size_t cascadeCount = std::min(shadowMaps_.size(),
			static_cast<std::size_t>(cascadeShadowAtlas_.cascadeCount()));
		std::array<bool, 3> dirtyCascade { false, false, false };
		std::size_t dirtyCount = 0u;
		for (std::size_t cascade = 0; cascade < cascadeCount; ++cascade) {
			const glm::mat4& shadowVp = shadowMaps_[cascade].lightViewProjection();
			const bool dirty = !canCacheCascades
				|| !cachedCascadeValid_[cascade]
				|| cachedCascadeVp_[cascade] != shadowVp;
			dirtyCascade[cascade] = dirty;
			if (dirty) {
				++dirtyCount;
			}
		}

		if (dirtyCount > 0u) {
			const bool allDirty = (dirtyCount == cascadeCount);
			const bool useStaticShadow = staticShadowPass_.isValid();
			shadowBatchTileDraws_.resize(cascadeCount);
			staticShadowBatchTileDraws_.resize(cascadeCount);
			instShadowBatchTileDraws_.resize(cascadeCount);
			shadowBatchTiles_.clear();
			staticShadowBatchTiles_.clear();
			instShadowBatchTiles_.clear();
			std::vector<Lotte::Gfx::ShadowPass::BatchTile> clearTiles;
			Lotte::Gfx::ShadowPass::BatchDraw clearDraw {};
			if (!allDirty && useStaticShadow && depthClearMesh_ && depthClearMesh_->isValid()
				&& depthClearData_) {
				clearDraw.mesh = depthClearMesh_->view(*depthClearData_);
				clearDraw.range = depthClearRange_;
				clearDraw.cullMode = Kld::CullMode::NoCulling;
				clearDraw.frontFace = shadowFrontFace;
				clearDraw.depthCompare = Kld::CompareOp::AlwaysPass;
			}
			for (std::size_t cascade = 0; cascade < cascadeCount; ++cascade) {
				if (!dirtyCascade[cascade])
					continue;
				shadowBatchTileDraws_[cascade].clear();
				staticShadowBatchTileDraws_[cascade].clear();
				instShadowBatchTileDraws_[cascade].clear();
				const Lotte::Gfx::PixelRect targetTile = cascadeShadowAtlas_.tile(
					static_cast<std::uint32_t>(cascade));
				const glm::mat4& shadowVp = shadowMaps_[cascade].lightViewProjection();
				if (!allDirty && clearDraw.mesh.isValid()) {
					clearTiles.push_back(Lotte::Gfx::ShadowPass::BatchTile {
						targetTile, glm::mat4(1.0f),
						std::span<const Lotte::Gfx::ShadowPass::BatchDraw>(&clearDraw, 1u) });
				}
				const Elv::Util::Frustum lightFrustum = Elv::Util::Frustum::fromViewProjection(
					shadowVp, Elv::Util::ClipDepthRange::ZeroToOne);
				const auto visit = [&](std::uint32_t nodeIndex, auto&& recurse) -> void {
					if (nodeIndex >= sceneNodes_.size())
						return;
					const NodeRecord& node = sceneNodes_[nodeIndex];
					if (!animationsActive && !node.bounds.isEmpty()
						&& Elv::Util::classify(lightFrustum, node.bounds) == Elv::Util::Visibility::Outside)
						return;
					for (const NodeRecord::Item& reference : node.items) {
						if (reference.draw >= draws_.size())
							continue;
						const MaterialDraw& draw = *draws_[reference.draw];
						if (!draw.drawable || !draw.uploaded || !draw.uploaded->isValid())
							continue;
						if (reference.item >= draw.items.size())
							continue;
						const DrawItem& item = draw.items[reference.item];
						if (!animationsActive
							&& Elv::Util::classify(lightFrustum, item.bounds) == Elv::Util::Visibility::Outside)
							continue;
						const MeshView mesh = draw.uploaded->view(*draw.mesh);
						if (instancedShadowPass_.isValid() && item.instances.isValid()) {
							instShadowBatchTileDraws_[cascade].push_back(
								makeShadowDraw(draw, item, mesh, true));
						} else if (useStaticShadow && item.uploadedMorph == nullptr) {
							staticShadowBatchTileDraws_[cascade].push_back(
								makeShadowDraw(draw, item, mesh, false));
						} else {
							shadowBatchTileDraws_[cascade].push_back(
								makeShadowDraw(draw, item, mesh, false));
						}
					}
					for (std::uint32_t child : node.children)
						recurse(child, recurse);
				};
				for (std::uint32_t root : sceneRoots_)
					visit(root, visit);
				sortShadowDraws(staticShadowBatchTileDraws_[cascade]);
				sortShadowDraws(shadowBatchTileDraws_[cascade]);
				if (!staticShadowBatchTileDraws_[cascade].empty()) {
					staticShadowBatchTiles_.push_back(Lotte::Gfx::ShadowPass::BatchTile {
						targetTile, shadowVp, staticShadowBatchTileDraws_[cascade] });
				}
				if (!shadowBatchTileDraws_[cascade].empty()) {
					shadowBatchTiles_.push_back(Lotte::Gfx::ShadowPass::BatchTile {
						targetTile, shadowVp, shadowBatchTileDraws_[cascade] });
				}
				if (!instShadowBatchTileDraws_[cascade].empty()) {
					instShadowBatchTiles_.push_back(Lotte::Gfx::ShadowPass::BatchTile {
						targetTile, shadowVp, instShadowBatchTileDraws_[cascade] });
				}
				if (canCacheCascades) {
					cachedCascadeVp_[cascade] = shadowVp;
					cachedCascadeValid_[cascade] = true;
				}
			}
			Lotte::Gfx::RenderPassOptions noClear;
			noClear.clearColor = false;
			noClear.clearDepth = false;
			if (!allDirty) {
				if (!clearTiles.empty()) {
					staticShadowPass_.recordBatch(*cascadeAtlas, clearTiles, noClear);
					commands.push({ Kld::Opcode::SetDepthStencilState,
						{ .opSetDepthStencilState = shadowDepth } });
				} else {
					Lotte::Gfx::RenderPassOptions clearShadow;
					clearShadow.clearColor = false;
					clearShadow.clearDepth = true;
					Lotte::Gfx::RenderPassScope clearOnly = cascadeAtlas->beginPass(commands, clearShadow);
				}
			} else {
				Lotte::Gfx::RenderPassOptions clearShadow;
				clearShadow.clearColor = false;
				clearShadow.clearDepth = true;
				if (!staticShadowBatchTiles_.empty()) {
					staticShadowPass_.recordBatch(*cascadeAtlas, staticShadowBatchTiles_, clearShadow);
					staticShadowBatchTiles_.clear();
				} else {
					shadowPass_.recordBatch(*cascadeAtlas, shadowBatchTiles_, clearShadow);
					shadowBatchTiles_.clear();
				}
			}
			if (!staticShadowBatchTiles_.empty()) {
				staticShadowPass_.recordBatch(*cascadeAtlas, staticShadowBatchTiles_, noClear);
			}
			if (!shadowBatchTiles_.empty()) {
				shadowPass_.recordBatch(*cascadeAtlas, shadowBatchTiles_, noClear);
			}
			if (profileEnabled_) {
				std::size_t count = 0u;
				for (std::size_t cascade = 0; cascade < cascadeCount; ++cascade) {
					if (!dirtyCascade[cascade])
						continue;
					count += staticShadowBatchTileDraws_[cascade].size()
						+ shadowBatchTileDraws_[cascade].size()
						+ instShadowBatchTileDraws_[cascade].size();
				}
				profShadowDraws_ = count;
			}
			if (instancedShadowPass_.isValid() && !instShadowBatchTiles_.empty()) {
				instancedShadowPass_.recordBatch(*cascadeAtlas, instShadowBatchTiles_, noClear);
			}
		} else if (profileEnabled_) {
			profShadowDraws_ = 0u;
		}
		if (grassEnabled_ && grassDraw_.isValid() && grassScatter_.isValid()
				&& !grassChunks_.empty() && grassBladeMesh_ && grassBladeMesh_->isValid()
				&& !grassBladeRanges_.empty()) {
			Lotte::Material::SurfaceConstants grassSurface;
			grassSurface.baseColour = glm::fvec4(1.0f, 1.0f, 1.0f, 1.0f);
			Lotte::Gfx::GrassDrawOptions grassOptions;
			grassOptions.time = float(animFrame_) / 60.0f;
			grassOptions.pass.clearColor = false;
			grassOptions.pass.clearDepth = false;
			for (std::size_t cascade = 0; cascade < cascadeCount; ++cascade) {
				const Lotte::Gfx::PixelRect targetTile = cascadeShadowAtlas_.tile(
					static_cast<std::uint32_t>(cascade));
				grassDraw_.recordShadow(*cascadeAtlas, shadowMaps_[cascade].lightViewProjection(),
					eye, frame_, grassSurface, grassScatter_, grassChunks_,
					grassBladeMesh_->view(*grassBladeData_), grassBladeRanges_.front(),
					grassOptions, &targetTile);
			}
		}
	}

	// Static spot and point shadows are cached until geometry, lights, or animations change.
	if (!staticShadowsDirty_ && !animationsActive) {
		shadowBlend.colorWriteMask = std::uint8_t(Kld::COLOR_WRITE_ALL);
		commands.push({ Kld::Opcode::SetBlendState, { .opSetBlendState = shadowBlend } });
		writeProfStamp(1u);
		if (profileEnabled_) {
			profShadowMs_ += msBetween(shadowCpuStart, ProfClock::now());
		}
		return;
	}

	std::vector<Elv::Util::Aabb> shadowCasterBounds;
	shadowCasterBounds.reserve(sceneNodes_.size());
	for (const NodeRecord& node : sceneNodes_) {
		if (!node.bounds.isEmpty())
			shadowCasterBounds.push_back(node.bounds);
	}
	const bool cullLightVolumes = !animationsActive && !shadowCasterBounds.empty();

	if (spotShadowArray_.isValid() && spotShadowTarget_.isValid()) {
		shadowBatchTileDraws_.clear();
		instShadowBatchTileDraws_.clear();
		shadowBatchTiles_.clear();
		instShadowBatchTiles_.clear();
		shadowBatchTileDraws_.reserve(Lotte::Gfx::MaxSpotShadowLights);
		instShadowBatchTileDraws_.reserve(Lotte::Gfx::MaxSpotShadowLights);
		for (std::uint32_t slot = 0; slot < Lotte::Gfx::MaxSpotShadowLights; ++slot) {
			const Lotte::Gfx::SpotShadowMap* map = spotShadowArray_.map(slot);
			if (map == nullptr || !map->isValid())
				continue;
			if (cullLightVolumes
				&& !Lotte::Gfx::spotShadowIntersectsBounds(*map, shadowCasterBounds))
				continue;
			const glm::mat4& vp = map->lightViewProjection();
			const Elv::Util::Frustum spotFrustum = Elv::Util::Frustum::fromViewProjection(
				vp, Elv::Util::ClipDepthRange::ZeroToOne);
			const Lotte::Gfx::PixelRect tile = Lotte::Gfx::spotShadowAtlasTile(slot, 1024);
			shadowBatchTileDraws_.emplace_back();
			instShadowBatchTileDraws_.emplace_back();
			auto& sDraws = shadowBatchTileDraws_.back();
			auto& iDraws = instShadowBatchTileDraws_.back();
			for (const auto& holder : draws_) {
				const MaterialDraw& draw = *holder;
				if (!draw.drawable || !draw.uploaded || !draw.uploaded->isValid())
					continue;
				const MeshView mesh = draw.uploaded->view(*draw.mesh);
				for (const DrawItem& item : draw.items) {
					if (!animationsActive && !item.bounds.isEmpty()
						&& Elv::Util::classify(spotFrustum, item.bounds)
							== Elv::Util::Visibility::Outside)
						continue;
					if (instancedShadowPass_.isValid() && item.instances.isValid())
						iDraws.push_back(makeShadowDraw(draw, item, mesh, true));
					else
						sDraws.push_back(makeShadowDraw(draw, item, mesh, false));
				}
			}
			if (!sDraws.empty())
				shadowBatchTiles_.push_back(Lotte::Gfx::ShadowPass::BatchTile { tile, vp, sDraws });
			if (!iDraws.empty())
				instShadowBatchTiles_.push_back(Lotte::Gfx::ShadowPass::BatchTile { tile, vp, iDraws });
		}
		Lotte::Gfx::RenderPassOptions clearShadow;
		clearShadow.clearColor = false;
		clearShadow.clearDepth = true;
		shadowPass_.recordBatch(spotShadowTarget_, shadowBatchTiles_, clearShadow);
		if (instancedShadowPass_.isValid() && !instShadowBatchTiles_.empty()) {
			Lotte::Gfx::RenderPassOptions noClear;
			noClear.clearColor = false;
			noClear.clearDepth = false;
			instancedShadowPass_.recordBatch(spotShadowTarget_, instShadowBatchTiles_, noClear);
		}
	}
	if (pointShadowArray_.isValid() && pointShadowAtlas_.isValid()) {
		shadowBatchTileDraws_.clear();
		instShadowBatchTileDraws_.clear();
		shadowBatchTiles_.clear();
		instShadowBatchTiles_.clear();
		shadowBatchTileDraws_.reserve(Lotte::Gfx::MaxPointShadowLights * Lotte::Gfx::PointShadowFaceCount);
		instShadowBatchTileDraws_.reserve(Lotte::Gfx::MaxPointShadowLights * Lotte::Gfx::PointShadowFaceCount);
		for (std::uint32_t slot = 0; slot < Lotte::Gfx::MaxPointShadowLights; ++slot) {
			const Lotte::Gfx::PointShadowMap* map = pointShadowArray_.map(slot);
			if (map == nullptr || !map->isValid())
				continue;
			const std::uint32_t faceMask = cullLightVolumes
				? Lotte::Gfx::cullPointShadowFaces(*map, shadowCasterBounds) : 0x3Fu;
			if (faceMask == 0u)
				continue;
			for (std::size_t face = 0; face < Lotte::Gfx::PointShadowFaceCount; ++face) {
				if ((faceMask & (1u << face)) == 0u)
					continue;
				const glm::mat4& vp = map->viewProjection(face);
				const Elv::Util::Frustum faceFrustum = Elv::Util::Frustum::fromViewProjection(
					vp, Elv::Util::ClipDepthRange::ZeroToOne);
				const Lotte::Gfx::PixelRect tile = Lotte::Gfx::pointShadowArrayAtlasTile(
					slot, face, pointShadowFaceSize);
				shadowBatchTileDraws_.emplace_back();
				instShadowBatchTileDraws_.emplace_back();
				auto& sDraws = shadowBatchTileDraws_.back();
				auto& iDraws = instShadowBatchTileDraws_.back();
				for (const auto& holder : draws_) {
					const MaterialDraw& draw = *holder;
					if (!draw.drawable || !draw.uploaded || !draw.uploaded->isValid())
						continue;
					const MeshView mesh = draw.uploaded->view(*draw.mesh);
					for (const DrawItem& item : draw.items) {
						if (!animationsActive && !item.bounds.isEmpty()
							&& Elv::Util::classify(faceFrustum, item.bounds)
								== Elv::Util::Visibility::Outside)
							continue;
						if (instancedShadowPass_.isValid() && item.instances.isValid())
							iDraws.push_back(makeShadowDraw(draw, item, mesh, true));
						else
							sDraws.push_back(makeShadowDraw(draw, item, mesh, false));
					}
				}
				if (!sDraws.empty())
					shadowBatchTiles_.push_back(Lotte::Gfx::ShadowPass::BatchTile { tile, vp, sDraws });
				if (!iDraws.empty())
					instShadowBatchTiles_.push_back(Lotte::Gfx::ShadowPass::BatchTile { tile, vp, iDraws });
			}
		}
		Lotte::Gfx::RenderPassOptions clearShadow;
		clearShadow.clearColor = false;
		clearShadow.clearDepth = true;
		shadowPass_.recordBatch(pointShadowAtlas_, shadowBatchTiles_, clearShadow);
		if (instancedShadowPass_.isValid() && !instShadowBatchTiles_.empty()) {
			Lotte::Gfx::RenderPassOptions noClear;
			noClear.clearColor = false;
			noClear.clearDepth = false;
			instancedShadowPass_.recordBatch(pointShadowAtlas_, instShadowBatchTiles_, noClear);
		}
	}
	shadowBlend.colorWriteMask = std::uint8_t(Kld::COLOR_WRITE_ALL);
	commands.push({ Kld::Opcode::SetBlendState, { .opSetBlendState = shadowBlend } });
	if (progress_.ready && !animationsActive)
		staticShadowsDirty_ = false;
	writeProfStamp(1u);
	if (profileEnabled_) {
		profShadowMs_ += msBetween(shadowCpuStart, ProfClock::now());
	}
	};

	const auto recordScene = [&] {
	const auto prepCpuStart = profileEnabled_ ? ProfClock::now() : ProfClock::time_point {};
	// `bWboit` with the emit pipelines installed: the transparent queue is summed into the WBOIT
	// accumulation/revealage targets (`WboitPass::recordEmit`) instead of being blended into the
	// scene target; `HdrChain::resolve` composites the resolved result.
	const bool wboitActive =
		wboit_ && hdr_->wboit().isValid() && hdr_->wboit().hasEmit();
	// The FFT ocean dispatches (`bWater`): spectrum, evolution, the two FFT passes, assemble and
	// the foam diffusion, recorded outside any render pass so the arrays are ready when the water
	// draw samples them.
	if (waterEnabled_ && oceanPass_.isValid()) {
		oceanSettings_.frameTime = float(animFrame_) / 60.0f;
		oceanPass_.record(commands, oceanSettings_);
	}
	// The probe grid (`bProbes`): one direct dispatch plus `probeBounces_` diffuse ping-pong
	// dispatches fills the `float4` probes from the frame's ambient term and the scene's
	// punctual lights; the forward shader reads the final buffer at storage slot 5.
	if (probesEnabled_ && probePass_) {
		Lotte::Gfx::ProbeUpdateSettings probeSettings;
		probeSettings.ambient = glm::vec3(frame_.ambient);
		probeSettings.bounces = probeBounces_;
		probeSettings.bounceAlbedo = glm::vec3(0.35f);
		const std::uint32_t lightCount = std::min<std::uint32_t>(lights_.count.x,
			Lotte::Gfx::ProbeUpdateMaxLights);
		if (lightCount > 0u) {
			probeSettings.lights.reserve(lightCount);
			for (std::uint32_t index = 0u; index < lightCount; ++index) {
				Lotte::Material::PunctualLight light;
				light.position = glm::vec3(lights_.positionRange[index]);
				light.intensity = lights_.positionRange[index].w;
				light.colour = glm::vec3(lights_.colourIntensity[index]);
				light.range = lights_.colourIntensity[index].w;
				light.kind = lights_.directionKind[index].w > 0.5f
					? Lotte::Material::LightKind::Spot : Lotte::Material::LightKind::Point;
				light.direction = glm::vec3(lights_.directionKind[index]);
				light.innerConeRadians = std::acos(std::clamp(lights_.cone[index].x, -1.0f, 1.0f));
				light.outerConeRadians = std::acos(std::clamp(lights_.cone[index].y, -1.0f, 1.0f));
				probeSettings.lights.push_back(light);
			}
		} else {
			probeSettings.lightPosition = glm::vec3(frame_.cameraPosition)
				+ glm::normalize(glm::vec3(frame_.lightDirection)) * 20.0f;
			probeSettings.lightColour = glm::vec3(frame_.lightColour);
			probeSettings.lightRange = 60.0f;
		}
		probePass_->record(commands, probeSettings);
		configureForwardPasses([this](Lotte::Gfx::ForwardPass& pass) {
			pass.setProbeBuffer(probePass_->probeBuffer(), probePass_->probeBufferBytes());
		});
	}
	// Build the CPU cluster map and record its upload before the render pass opens. The shader
	// consumes the packed map from sampled-texture slot 6.
	buildClusterMap();
	writeProfStamp(2u);
	// Clear explicitly instead of making the first material's pass do it. If every material draw
	// is skipped (a partially resident batch, a zero-index mesh) the target would otherwise keep
	// its uninitialised black contents, and the root presentation would show a black window with
	// no indication that the clear itself is the part that failed. Depth clears respect the
	// current depth write mask, and the post chain disabled it last frame, so re-enable it first.
	Kld::OpSetDepthStencilState clearDepthState {};
	clearDepthState.depthTestEnabled = true;
	clearDepthState.depthWriteEnabled = true;
	clearDepthState.depthCompare = Kld::CompareOp::AlwaysPass;
	clearDepthState.stencilTestEnabled = false;
	commands.push({ Kld::Opcode::SetDepthStencilState,
		{ .opSetDepthStencilState = clearDepthState } });
	if (!deferredEnabled_) {
		Lotte::Gfx::RenderPassOptions clearOptions;
		clearOptions.clearColor = true;
		clearOptions.clearDepth = true;
		Lotte::Gfx::RenderPassScope clearPass = hdr_->sceneTarget().beginPass(commands, clearOptions);
	}
	if (hasTransmissiveDraws_ && hdr_->transmissionSurfaceTarget().isValid()) {
		Lotte::Gfx::RenderPassOptions clearOptions;
		clearOptions.clearColor = true;
		clearOptions.clearDepth = true;
		Lotte::Gfx::RenderPassScope clearPass =
			hdr_->transmissionSurfaceTarget().beginPass(commands, clearOptions);
	}
	writeProfStamp(3u);
	// The sky sits between the clear and the opaque geometry. It has no depth test or write, so
	// the scene's interiors cover it and only openings and the exterior reveal the cube-map.
	if (!deferredEnabled_ && skybox_.isValid() && skyCube_.id() != 0) {
		// The skybox is a compute dispatch into the scene colour image, recorded between the
		// clear pass and the forward draws - not inside a render pass, because compute work
		// cannot run inside one.
		skybox_.prepare(glm::inverse(canonicalViewProjection));
		skybox_.record(hdr_->sceneTarget(), skyCube_.id());
	}
	writeProfStamp(4u);

	// Upload the punctual-light block once per frame; the pass binds it for every draw.
	configureForwardPasses([this](Lotte::Gfx::ForwardPass& pass) { pass.setLights(lights_); });

	const auto handleFor = [this](Euph::Asset::AssetId asset) -> Kld::HandleId {
		if (asset == 0)
			return 0;
		const std::optional<Kld::HandleId> handle = gpuStreamer_.handle(asset);
		return handle ? *handle : 0;
	};
	std::array<Kld::HandleId, 3> cascadeShadowHandles {};
	if (cascadeShadowAtlas_.isValid()) {
		cascadeShadowHandles.fill(cascadeShadowAtlas_.depthImage());
	}
	const Kld::FrontFace sceneFrontFace = context_->resources().conventions().frontFace(
		Kld::FrontFace::CounterClockwise);
	const auto makeForwardBatchDraw = [&](const MaterialDraw& draw, const DrawItem& item,
										  bool instanced, bool depthPrepassed) {
		Lotte::Gfx::ForwardPass::BatchDraw bd;
		bd.mesh = draw.uploaded->view(*draw.mesh);
		bd.range = item.range;
		bd.surface = draw.surface;
		bd.materialSurface = draw.materialSurface;
		bd.hasMaterialSurface = true;
		bd.textures.baseColour = handleFor(draw.textures.baseColour);
		bd.textures.metallicRoughness = handleFor(draw.textures.metallicRoughness);
		bd.textures.normal = handleFor(draw.textures.normal);
		bd.textures.occlusion = handleFor(draw.textures.occlusion);
		bd.textures.emissive = handleFor(draw.textures.emissive);
		bd.textures.heightMap = handleFor(draw.textures.heightMap);
		bd.textures.clearcoat = handleFor(draw.textures.clearcoat);
		bd.textures.clearcoatRoughness = handleFor(draw.textures.clearcoatRoughness);
		bd.textures.clearcoatNormal = handleFor(draw.textures.clearcoatNormal);
		bd.textures.sheenColour = handleFor(draw.textures.sheenColour);
		bd.textures.sheenRoughness = handleFor(draw.textures.sheenRoughness);
		bd.textures.transmission = handleFor(draw.textures.transmission);
		bd.textures.thickness = handleFor(draw.textures.thickness);
		bd.textures.iridescence = handleFor(draw.textures.iridescence);
		bd.textures.iridescenceThickness = handleFor(draw.textures.iridescenceThickness);
		bd.textures.anisotropy = handleFor(draw.textures.anisotropy);
		bd.textures.specular = handleFor(draw.textures.specular);
		bd.textures.specularColour = handleFor(draw.textures.specularColour);
		bd.textures.multiscatterColour = handleFor(draw.textures.multiscatterColour);
		if (proceduralReady_) {
			const Lotte::Gfx::MaterialTextureHandles procedural = proceduralTextures_.handles();
			bd.textures.baseColour = procedural.baseColour;
			bd.textures.metallicRoughness = procedural.metallicRoughness;
			bd.textures.normal = procedural.normal;
			bd.textures.occlusion = procedural.occlusion;
			bd.textures.emissive = procedural.emissive;
			bd.surface.baseColour = glm::fvec4(1.0f, 1.0f, 1.0f, bd.surface.baseColour.a);
			bd.surface.surfaceParameters.x = 1.0f;
			bd.surface.surfaceParameters.y = 1.0f;
			bd.surface.surfaceParameters.z = 1.0f;
		}
		bd.samplers = draw.samplers;
		bd.state = draw.state;
		if (depthPrepassed) {
			bd.state.depth.writeEnabled = false;
			bd.state.depth.compare = Kld::CompareOp::LessOrEqual;
		}
		bd.frontFace = sceneFrontFace;
		bd.pipelineCache = &materialPipelineCache_;
		if (instanced) {
			bd.instanceBuffer = item.instances.handle();
			bd.instanceCount = item.instances.count();
		} else {
			bd.morph = item.uploadedMorph.get();
			bd.morphSet = item.morphTargets.get();
			bd.morphVertexBase = item.vertexBase;
		}
		return bd;
	};
	(void)bindMorph;
	opaqueRefs_.clear();
	transparentRefs_.clear();
	std::vector<VisibleRef>& opaqueRefs = opaqueRefs_;
	std::vector<VisibleRef>& transparentRefs = transparentRefs_;
	// Rebuild the flat candidate list whenever draw/item topology changes so Hi-Z indices stay aligned.
	std::size_t totalItems = 0u;
	for (const std::unique_ptr<MaterialDraw>& draw : draws_)
		totalItems += draw->items.size();
	if (drawItemCandidateOffsets_.size() != draws_.size()
			|| hiZCandidateBounds_.size() != totalItems) {
		drawItemCandidateOffsets_.assign(draws_.size(), 0u);
		hiZCandidateBounds_.clear();
		hiZCandidateBounds_.reserve(totalItems);
		for (std::size_t d = 0u; d < draws_.size(); ++d) {
			drawItemCandidateOffsets_[d] = static_cast<std::uint32_t>(hiZCandidateBounds_.size());
			for (const DrawItem& item : draws_[d]->items)
				hiZCandidateBounds_.push_back(item.bounds);
		}
		if (hiZConsumer_)
			hiZConsumer_->clearVerdicts();
		previousOcclusionPoseValid_ = false;
	} else {
		for (std::size_t d = 0u; d < draws_.size(); ++d) {
			const std::uint32_t base = drawItemCandidateOffsets_[d];
			for (std::size_t i = 0u; i < draws_[d]->items.size(); ++i)
				hiZCandidateBounds_[base + i] = draws_[d]->items[i].bounds;
		}
	}
	const bool applyHiZVerdicts = hiZConsumer_ && hiZConsumer_->hasVerdicts()
		&& previousOcclusionPoseValid_ && !animationsActive
		&& glm::length(eye - previousOcclusionEye_) <= 0.5f
		&& glm::dot(camera_->forward(), previousOcclusionForward_) >= 0.995f;
	occludedItems_ = 0u;
	const auto collectReference = [&](std::size_t drawIndex, std::size_t itemIndex) {
		if (drawIndex >= draws_.size())
			return;
		const MaterialDraw& draw = *draws_[drawIndex];
		if (!draw.drawable || !draw.uploaded || !draw.uploaded->isValid()
			|| itemIndex >= draw.items.size())
			return;
		const DrawItem& item = draw.items[itemIndex];
		if (!animationsActive && Elv::Util::classify(frustum, item.bounds) == Elv::Util::Visibility::Outside)
			return;
		if (applyHiZVerdicts && drawIndex < drawItemCandidateOffsets_.size()) {
			const std::size_t candidate = drawItemCandidateOffsets_[drawIndex] + itemIndex;
			if (hiZConsumer_->verdict(candidate) == Lotte::Gfx::OcclusionVerdict::Occluded) {
				++occludedItems_;
				return;
			}
		}
		if (draw.state.blend.enabled || draw.state.queue == Lotte::Material::RenderQueue::Transparent)
			transparentRefs.push_back(VisibleRef { drawIndex, itemIndex });
		else
			opaqueRefs.push_back(VisibleRef { drawIndex, itemIndex });
	};
	const auto visitScene = [&](std::uint32_t nodeIndex, auto&& recurse) -> void {
		if (nodeIndex >= sceneNodes_.size())
			return;
		const NodeRecord& node = sceneNodes_[nodeIndex];
		if (!animationsActive && !node.bounds.isEmpty()
			&& Elv::Util::classify(frustum, node.bounds) == Elv::Util::Visibility::Outside)
			return;
		for (const NodeRecord::Item& reference : node.items)
			collectReference(reference.draw, reference.item);
		for (std::uint32_t child : node.children)
			recurse(child, recurse);
	};
	if (sceneRoots_.empty()) {
		for (std::size_t draw = 0; draw < draws_.size(); ++draw)
			for (std::size_t item = 0; item < draws_[draw]->items.size(); ++item)
				collectReference(draw, item);
	} else {
		for (std::uint32_t root : sceneRoots_)
			visitScene(root, visitScene);
	}
	// Sort opaque draws: solid opaques before alpha-mask cutouts, then cull mode, then material
	// index (minimizes descriptor/pipeline churn), then front-to-back distance (early-Z).
	const auto isAlphaTested = [](const MaterialDraw& draw) noexcept {
		return (draw.surface.flags.y & Lotte::Material::SurfaceConstants::AlphaTestFlag) != 0u;
	};
	std::sort(opaqueRefs.begin(), opaqueRefs.end(),
		[&](const VisibleRef& left, const VisibleRef& right) {
			const MaterialDraw& ld = *draws_[left.draw];
			const MaterialDraw& rd = *draws_[right.draw];
			const bool la = isAlphaTested(ld);
			const bool ra = isAlphaTested(rd);
			if (la != ra)
				return !la;
			if (ld.state.cull != rd.state.cull)
				return static_cast<int>(ld.state.cull) < static_cast<int>(rd.state.cull);
			if (left.draw != right.draw)
				return left.draw < right.draw;
			const glm::vec3 lVec = glm::vec3(ld.items[left.item].bounds.centre()) - eye;
			const glm::vec3 rVec = glm::vec3(rd.items[right.item].bounds.centre()) - eye;
			return glm::dot(lVec, lVec) < glm::dot(rVec, rVec);
		});
	// Transparent materials blend over whatever is already in the target, so they have to come
	// after the opaque and alpha-tested queues (which write their colour and depth). Back-to-front
	// order among them keeps overlapping panes looking right.
	std::sort(transparentRefs.begin(), transparentRefs.end(),
		[&](const VisibleRef& left, const VisibleRef& right) {
			const float leftDistance = glm::length(glm::vec3(
				draws_[left.draw]->items[left.item].bounds.centre()) - eye);
			const float rightDistance = glm::length(glm::vec3(
				draws_[right.draw]->items[right.item].bounds.centre()) - eye);
			return leftDistance > rightDistance;
		});

	depthPrepassDraws_.clear();
	staticDepthPrepassDraws_.clear();
	instDepthPrepassDraws_.clear();
	earlyZOpaqueBatchDraws_.clear();
	coreEarlyZOpaqueBatchDraws_.clear();
	instEarlyZOpaqueBatchDraws_.clear();
	coreInstEarlyZOpaqueBatchDraws_.clear();
	opaqueBatchDraws_.clear();
	coreOpaqueBatchDraws_.clear();
	instOpaqueBatchDraws_.clear();
	coreInstOpaqueBatchDraws_.clear();
	transmissiveBatchDraws_.clear();
	graphStaticCount_ = 0u;
	graphInstCount_ = 0u;
	graphStaticInstIndices_.clear();
	graphInstInstIndices_.clear();
	graphStaticDraws_.clear();
	graphInstDraws_.clear();
	if (graphMaterialsEnabled_ && !deferredEnabled_) {
		graphStaticInstIndices_.reserve(opaqueRefs.size());
		graphInstInstIndices_.reserve(opaqueRefs.size());
		graphStaticDraws_.reserve(opaqueRefs.size());
		graphInstDraws_.reserve(opaqueRefs.size());
	}
	const auto isGraphCoreEligible = [&](const Lotte::Gfx::ForwardPass::BatchDraw& bd,
										 const DrawItem& item, bool coreOk) noexcept {
		if (!graphMaterialsEnabled_ || deferredEnabled_ || !coreOk || item.uploadedMorph != nullptr) {
			return false;
		}
		if (std::abs(bd.materialSurface.surface.x - 1.5f) > 0.01f) {
			return false;
		}
		if (bd.materialSurface.specular.x < 0.999f || bd.materialSurface.specular.y < 0.999f
			|| bd.materialSurface.specular.z < 0.999f || bd.materialSurface.specular.w < 0.999f) {
			return false;
		}
		for (std::size_t s = 0u; s < Lotte::Material::MaterialUniformSlotCount; ++s) {
			const glm::fvec4& r0 = bd.materialSurface.uvRow0[s];
			const glm::fvec4& r1 = bd.materialSurface.uvRow1[s];
			if (r0 != glm::fvec4(1.0f, 0.0f, 0.0f, 0.0f)
				|| r1 != glm::fvec4(0.0f, 1.0f, 0.0f, 0.0f)) {
				return false;
			}
		}
		return true;
	};
	const auto enqueueGraphDraw = [&](const Lotte::Gfx::ForwardPass::BatchDraw& bd,
									  bool isInstanced) {
		Spirv::Graph::Builtins::LambertCoreOptions opts;
		opts.alphaMasked = false;
		opts.useBaseColourMap = (bd.textures.baseColour != 0u);
		opts.useMetallicRoughnessMap = (bd.textures.metallicRoughness != 0u);
		opts.useNormalMap = (bd.textures.normal != 0u && bd.surface.surfaceParameters.z > 0.0f);
		opts.useOcclusion = (bd.surface.flags.z != 0u && bd.textures.occlusion != 0u);
		opts.useEmissive = (bd.surface.emissive.a > 0.0f
			&& (bd.surface.emissive.r > 0.0f || bd.surface.emissive.g > 0.0f
				|| bd.surface.emissive.b > 0.0f)
			&& bd.textures.emissive != 0u);
		opts.useShadows = (frame_.shadowParameters.x > 0.5f);
		opts.useCascadedShadows = opts.useShadows
			&& (frame_.shadowCascadeSplits.z > 1.5f || frame_.shadowAtlas.x > 0.5f);
		opts.useFog = (frame_.fogParameters.a > 0.0f);
		if (frame_.environmentParameters.x > 1.5f) {
			opts.iblMode = Spirv::Graph::Builtins::IblMode::Prefiltered;
		} else if (frame_.environmentParameters.x > 0.5f) {
			opts.iblMode = Spirv::Graph::Builtins::IblMode::RawCube;
		} else {
			opts.iblMode = Spirv::Graph::Builtins::IblMode::None;
		}
		opts.useIbl = (opts.iblMode != Spirv::Graph::Builtins::IblMode::None);
		opts.useClusteredLights = (lights_.count.x > 0u && lights_.clusterGrid.w == 2u
			&& lights_.clusterViewport.x > 0.0f);
		opts.useAreaLight = (lights_.areaCount.x > 0u);
		opts.unlit = (bd.surface.flags.x != 0u);

		const std::uint32_t archKey =
			(opts.useBaseColourMap ? (1u << 0) : 0u)
			| (opts.useMetallicRoughnessMap ? (1u << 1) : 0u)
			| (opts.useNormalMap ? (1u << 2) : 0u)
			| (opts.useOcclusion ? (1u << 3) : 0u)
			| (opts.useEmissive ? (1u << 4) : 0u)
			| (opts.useShadows ? (1u << 5) : 0u)
			| (opts.useCascadedShadows ? (1u << 6) : 0u)
			| (opts.useFog ? (1u << 7) : 0u)
			| (static_cast<std::uint32_t>(opts.iblMode) << 8)
			| (opts.useClusteredLights ? (1u << 10) : 0u)
			| (opts.useAreaLight ? (1u << 11) : 0u)
			| (opts.unlit ? (1u << 12) : 0u)
			| (isInstanced ? (1u << 13) : 0u);

		std::shared_ptr<const Lotte::Gfx::CompiledGraphMaterial> compiled;
		if (const auto found = graphArchetypes_.find(archKey); found != graphArchetypes_.end()) {
			compiled = found->second;
		} else {
			compiled = graphMaterialCache_.compile(
				Spirv::Graph::Builtins::buildLambertCoreGraph(opts),
				nullptr, nullptr, nullptr, isInstanced);
			if (!compiled || !compiled->ok()) {
				Sandbox::log("GraphMaterials: compile failed (key=0x%x): %s", archKey,
					compiled ? compiled->diagnostic.c_str() : "null");
				return false;
			}
			graphArchetypes_.emplace(archKey, compiled);
		}

		// Reuse existing GraphMaterialInstance objects to keep unordered_map buckets warm.
		std::size_t instIdx = 0u;
		auto& pool = isInstanced ? graphInstInstances_ : graphStaticInstances_;
		std::size_t& count = isInstanced ? graphInstCount_ : graphStaticCount_;
		if (count >= pool.size()) {
			pool.emplace_back();
		}
		instIdx = count++;
		Lotte::Gfx::GraphMaterialInstance& inst = pool[instIdx];
		inst.uniformOverrides.clear();
		inst.textureOverrides.clear();
		inst.samplerOverrides.clear();
		inst.storageBufferOverrides.clear();
		inst.compiled = std::move(compiled);
		inst.renderState = bd.state;
		inst.uniformOverrides[0u] = bd.surface.surfaceParameters;
		inst.uniformOverrides[1u] = bd.surface.baseColour;
		if (opts.useEmissive) {
			inst.uniformOverrides[2u] = bd.surface.emissive;
		}
		if (opts.useClusteredLights) {
			inst.uniformOverrides[3u] = glm::fvec4(
				nearPlane_, farPlane_, lights_.clusterViewport.z, float(lights_.count.x));
			const float vpY = lights_.clusterViewport.w > 0.5f
				? -lights_.clusterViewport.y : lights_.clusterViewport.y;
			inst.uniformOverrides[4u] = glm::fvec4(
				lights_.clusterViewport.x, vpY,
				float(lights_.clusterGrid.x), float(lights_.clusterGrid.y));
		}
		if (opts.useAreaLight) {
			inst.uniformOverrides[5u] = lights_.areaPositionWidth[0];
			inst.uniformOverrides[6u] = lights_.areaRightHeight[0];
			inst.uniformOverrides[7u] = lights_.areaUp[0];
			inst.uniformOverrides[8u] = lights_.areaColour[0];
		}
		Lotte::Gfx::ForwardPass& targetPass = isInstanced ? coreInstancedOpaquePass_ : coreOpaquePass_;
		const auto setTex = [&](std::uint32_t paramIdx, Kld::HandleId h,
								const Lotte::Material::SamplerDescription& sDesc) {
			if (h != 0u) {
				inst.textureOverrides[paramIdx] = h;
			}
			inst.samplerOverrides[paramIdx] = targetPass.resolveSampler(sDesc);
		};
		if (opts.useBaseColourMap) {
			setTex(1u, bd.textures.baseColour, bd.samplers.slots[1]);
		}
		if (opts.useMetallicRoughnessMap) {
			setTex(2u, bd.textures.metallicRoughness, bd.samplers.slots[2]);
		}
		if (opts.useNormalMap) {
			setTex(3u, bd.textures.normal, bd.samplers.slots[3]);
		}
		if (opts.useOcclusion) {
			setTex(4u, bd.textures.occlusion, bd.samplers.slots[4]);
		}
		if (opts.useEmissive) {
			setTex(5u, bd.textures.emissive, bd.samplers.slots[5]);
		}

		Lotte::Gfx::ForwardPass::GraphBatchDraw gd;
		gd.mesh = bd.mesh;
		gd.range = bd.range;
		gd.state = bd.state;
		gd.frontFace = bd.frontFace;
		gd.pipelineCache = bd.pipelineCache;
		gd.instanceBuffer = bd.instanceBuffer;
		gd.instanceCount = bd.instanceCount;
		if (isInstanced) {
			graphInstInstIndices_.push_back(instIdx);
			graphInstDraws_.push_back(std::move(gd));
		} else {
			graphStaticInstIndices_.push_back(instIdx);
			graphStaticDraws_.push_back(std::move(gd));
		}
		return true;
	};
	const bool useTransmissionTarget = hdr_->transmissionSurfaceTarget().isValid();
	const bool ssdActive = hdr_ && hdr_->description().screenSpaceDisplacement.enabled;
	if (!deferredEnabled_) {
	for (const VisibleRef& reference : opaqueRefs) {
		const MaterialDraw& draw = *draws_[reference.draw];
		const DrawItem& item = draw.items[reference.item];
		const bool toTransmission = draw.transmissive && useTransmissionTarget;
		const bool instancedItem = instancedPass_.isValid() && item.instances.isValid();
		const bool prepassEligible = !toTransmission && !isAlphaTested(draw) && shadowPass_.isValid();
		const bool earlyZEligible = prepassEligible
			&& draw.materialSurface.surface.w <= 0.0f && opaquePass_.isValid();
		if (prepassEligible) {
			Lotte::Gfx::ShadowPass::BatchDraw pd;
			pd.mesh = draw.uploaded->view(*draw.mesh);
			pd.range = item.range;
			pd.cullMode = draw.state.cull;
			pd.frontFace = sceneFrontFace;
			if (instancedItem && instancedShadowPass_.isValid()) {
				pd.instances = &item.instances;
				instDepthPrepassDraws_.push_back(pd);
			} else if (!instancedItem && staticShadowPass_.isValid() && item.uploadedMorph == nullptr) {
				staticDepthPrepassDraws_.push_back(pd);
			} else if (!instancedItem) {
				pd.morph = item.uploadedMorph.get();
				pd.morphSet = item.morphTargets.get();
				pd.morphVertexBase = item.vertexBase;
				depthPrepassDraws_.push_back(pd);
			}
		}
		Lotte::Gfx::ForwardPass::BatchDraw bd = makeForwardBatchDraw(
			draw, item, instancedItem, !toTransmission && prepassEligible);
		const bool coreEligible = Lotte::Gfx::isCorePbrEligible(
			frame_, bd.surface, bd.materialSurface, bd.textures, ssdActive);
		if (toTransmission) {
			bd.state.depth = draw.state.depth;
			transmissiveBatchDraws_.push_back(std::move(bd));
		} else if (instancedItem) {
			if (earlyZEligible && instancedOpaquePass_.isValid()) {
				if (isGraphCoreEligible(bd, item, coreEligible)
					&& coreInstancedOpaquePass_.isValid() && enqueueGraphDraw(bd, true)) {
					continue;
				}
				if (coreEligible && coreInstancedOpaquePass_.isValid())
					coreInstEarlyZOpaqueBatchDraws_.push_back(std::move(bd));
				else
					instEarlyZOpaqueBatchDraws_.push_back(std::move(bd));
			} else {
				if (coreEligible && coreInstancedPass_.isValid())
					coreInstOpaqueBatchDraws_.push_back(std::move(bd));
				else
					instOpaqueBatchDraws_.push_back(std::move(bd));
			}
		} else if (earlyZEligible) {
			if (isGraphCoreEligible(bd, item, coreEligible)
				&& coreOpaquePass_.isValid() && enqueueGraphDraw(bd, false)) {
				continue;
			}
			if (coreEligible && item.uploadedMorph == nullptr && coreOpaquePass_.isValid())
				coreEarlyZOpaqueBatchDraws_.push_back(std::move(bd));
			else
				earlyZOpaqueBatchDraws_.push_back(std::move(bd));
		} else {
			if (coreEligible && item.uploadedMorph == nullptr && corePass_.isValid())
				coreOpaqueBatchDraws_.push_back(std::move(bd));
			else
				opaqueBatchDraws_.push_back(std::move(bd));
		}
	}
	}

	Lotte::Gfx::RenderPassOptions noClearOptions;
	noClearOptions.clearColor = false;
	noClearOptions.clearDepth = false;
	const auto prepassCpuStart = profileEnabled_ ? ProfClock::now() : ProfClock::time_point {};
	if (profileEnabled_) {
		profPrepMs_ += msBetween(prepCpuStart, prepassCpuStart);
		profPrepassDraws_ = depthPrepassDraws_.size() + staticDepthPrepassDraws_.size()
			+ instDepthPrepassDraws_.size();
		profCoreOpaqueDraws_ = coreEarlyZOpaqueBatchDraws_.size()
			+ coreInstEarlyZOpaqueBatchDraws_.size() + coreOpaqueBatchDraws_.size()
			+ coreInstOpaqueBatchDraws_.size() + graphStaticDraws_.size() + graphInstDraws_.size();
		profOpaqueDraws_ = earlyZOpaqueBatchDraws_.size() + instEarlyZOpaqueBatchDraws_.size()
			+ opaqueBatchDraws_.size() + instOpaqueBatchDraws_.size()
			+ profCoreOpaqueDraws_ + transmissiveBatchDraws_.size();
		profTranspDraws_ = transparentRefs.size();
		profCoreTranspDraws_ = 0u;
	}

	// Batched depth prepass: fills the scene depth buffer with colour writes disabled so skybox
	// pixels stay intact and the opaque PBR uber-shader skips every occluded fragment via early-Z.
	if (!deferredEnabled_ && (!staticDepthPrepassDraws_.empty() || !depthPrepassDraws_.empty()
		|| !instDepthPrepassDraws_.empty())) {
		Kld::OpSetDepthStencilState preDepth {};
		preDepth.depthTestEnabled = true;
		preDepth.depthWriteEnabled = true;
		preDepth.depthCompare = Kld::CompareOp::LessOrEqual;
		preDepth.stencilTestEnabled = false;
		commands.push({ Kld::Opcode::SetDepthStencilState,
			{ .opSetDepthStencilState = preDepth } });
		Kld::OpSetBlendState preBlend {};
		preBlend.enabled = false;
		preBlend.srcColor = Kld::BlendFactor::One;
		preBlend.dstColor = Kld::BlendFactor::Zero;
		preBlend.colorOp = Kld::BlendOp::Add;
		preBlend.srcAlpha = Kld::BlendFactor::One;
		preBlend.dstAlpha = Kld::BlendFactor::Zero;
		preBlend.alphaOp = Kld::BlendOp::Add;
		preBlend.colorWriteMask = 0u;
		commands.push({ Kld::Opcode::SetBlendState, { .opSetBlendState = preBlend } });

		const Lotte::Gfx::PixelRect fullTile { 0.0f, 0.0f,
			static_cast<float>(hdr_->sceneTarget().width()),
			static_cast<float>(hdr_->sceneTarget().height()) };
		if (!staticDepthPrepassDraws_.empty() && staticShadowPass_.isValid()) {
			const Lotte::Gfx::ShadowPass::BatchTile tile {
				fullTile, frame_.viewProjection, staticDepthPrepassDraws_ };
			staticShadowPass_.recordBatch(hdr_->sceneTarget(),
				std::span<const Lotte::Gfx::ShadowPass::BatchTile>(&tile, 1u), noClearOptions);
		}
		if (!depthPrepassDraws_.empty()) {
			const Lotte::Gfx::ShadowPass::BatchTile tile {
				fullTile, frame_.viewProjection, depthPrepassDraws_ };
			shadowPass_.recordBatch(hdr_->sceneTarget(),
				std::span<const Lotte::Gfx::ShadowPass::BatchTile>(&tile, 1u), noClearOptions);
		}
		if (!instDepthPrepassDraws_.empty() && instancedShadowPass_.isValid()) {
			const Lotte::Gfx::ShadowPass::BatchTile tile {
				fullTile, frame_.viewProjection, instDepthPrepassDraws_ };
			instancedShadowPass_.recordBatch(hdr_->sceneTarget(),
				std::span<const Lotte::Gfx::ShadowPass::BatchTile>(&tile, 1u), noClearOptions);
		}

		preBlend.colorWriteMask = std::uint8_t(Kld::COLOR_WRITE_ALL);
		commands.push({ Kld::Opcode::SetBlendState, { .opSetBlendState = preBlend } });
	}
	writeProfStamp(5u);
	const auto forwardCpuStart = profileEnabled_ ? ProfClock::now() : ProfClock::time_point {};
	if (profileEnabled_) {
		profPrepassMs_ += msBetween(prepassCpuStart, forwardCpuStart);
	}

	const auto recordTransparentForward = [&](const Lotte::Gfx::RenderTarget& target) {
		transparentBatchDraws_.clear();
		coreTransparentBatchDraws_.clear();
		instTransparentBatchDraws_.clear();
		coreInstTransparentBatchDraws_.clear();
		bool allTranspCore = true;
		bool allInstTranspCore = true;
		for (const VisibleRef& reference : transparentRefs) {
			const MaterialDraw& draw = *draws_[reference.draw];
			const DrawItem& item = draw.items[reference.item];
			const bool instancedItem = instancedPass_.isValid() && item.instances.isValid();
			Lotte::Gfx::ForwardPass::BatchDraw bd =
				makeForwardBatchDraw(draw, item, instancedItem, false);
			const bool coreEligible = Lotte::Gfx::isCorePbrEligible(
				frame_, bd.surface, bd.materialSurface, bd.textures, ssdActive);
			if (instancedItem) {
				if (!coreEligible || !coreInstancedPass_.isValid())
					allInstTranspCore = false;
				instTransparentBatchDraws_.push_back(std::move(bd));
			} else {
				if (!coreEligible || item.uploadedMorph != nullptr || !corePass_.isValid())
					allTranspCore = false;
				transparentBatchDraws_.push_back(std::move(bd));
			}
		}
		if (!transparentBatchDraws_.empty()) {
			const bool useCore = allTranspCore && corePass_.isValid();
			if (profileEnabled_ && useCore)
				profCoreTranspDraws_ += transparentBatchDraws_.size();
			Lotte::Gfx::ForwardPass& tp = useCore ? corePass_ : pass_;
			tp.recordBatch(target, frame_, transparentBatchDraws_,
				cascadeShadowHandles, noClearOptions);
		}
		if (!instTransparentBatchDraws_.empty() && instancedPass_.isValid()) {
			const bool useCore = allInstTranspCore && coreInstancedPass_.isValid();
			if (profileEnabled_ && useCore)
				profCoreTranspDraws_ += instTransparentBatchDraws_.size();
			Lotte::Gfx::ForwardPass& itp = useCore ? coreInstancedPass_ : instancedPass_;
			itp.recordBatch(target, frame_, instTransparentBatchDraws_,
				cascadeShadowHandles, noClearOptions);
		}
	};
	const bool grassActive = grassEnabled_ && grassDraw_.isValid() && grassScatter_.isValid()
		&& !grassChunks_.empty() && grassBladeMesh_ && grassQuadMesh_
		&& grassBladeMesh_->isValid() && grassQuadMesh_->isValid()
		&& !grassBladeRanges_.empty() && !grassQuadRanges_.empty();
	const auto recordGrassOverlay = [&](const Lotte::Gfx::RenderTarget& target) {
		if (!grassActive)
			return;
		Lotte::Material::SurfaceConstants grassSurface;
		grassSurface.baseColour = glm::fvec4(1.0f, 1.0f, 1.0f, 1.0f);
		grassSurface.surfaceParameters = glm::fvec4(0.0f, 0.85f, 1.0f, 0.0f);
		Lotte::Gfx::GrassDrawOptions grassOptions;
		grassOptions.time = float(animFrame_) / 60.0f;
		grassDraw_.record(target, frame_, grassSurface, camera, grassScatter_,
			grassChunks_, grassBladeMesh_->view(*grassBladeData_), grassBladeRanges_.front(),
			grassQuadMesh_->view(*grassQuadData_), grassQuadRanges_.front(), grassOptions);
	};
	const bool waterActive = waterEnabled_ && waterPass_.isValid() && oceanPass_.isValid()
		&& waterGridMesh_ && waterGridMesh_->isValid() && !waterGridRanges_.empty();
	const auto recordWaterOverlay = [&](const Lotte::Gfx::RenderTarget& target,
										Kld::HandleId normalImage,
										const std::function<void()>& beforeWaterDraw) {
		if (!waterActive)
			return;
		Lotte::Gfx::WaterDrawOptions waterOptions;
		waterOptions.cascades = oceanSettings_.cascades;
		waterOptions.patchSize = oceanSettings_.patchSize;
		waterOptions.environmentCube = skyCube_.id();
		waterOptions.foamTexture = oceanPass_.foamTexture();
		{
			const glm::fvec3 sun(std::max(frame_.lightColour.x, 1.0e-3f),
				std::max(frame_.lightColour.y, 1.0e-3f), std::max(frame_.lightColour.z, 1.0e-3f));
			const Lotte::Material::WaterSettings reference {};
			waterOptions.settings.scatterColour = reference.scatterColour / sun;
			waterOptions.settings.bubbleColour = reference.bubbleColour / sun;
		}
		const float texel0 = oceanSettings_.patchSize / float(oceanSettings_.size);
		const float vertexSpacing = 100.0f / 64.0f;
		waterOptions.vertexLodBias = std::log2(std::max(vertexSpacing / texel0, 1.0e-3f));
		const bool traceReflection = reflectionPass_.isValid() && reflectionTarget_.has_value()
			&& reflectionSurface_.has_value();
		if (traceReflection) {
			Lotte::Gfx::WaterDrawOptions surfaceOptions = waterOptions;
			surfaceOptions.pass = Lotte::Gfx::RenderPassOptions { true, true };
			waterPass_.recordSurface(*reflectionSurface_, frame_, oceanPass_.displacementTexture(),
				oceanPass_.slopeTexture(), waterGridMesh_->view(*waterGridData_),
				waterGridRanges_.front(), surfaceOptions);
			Lotte::Gfx::ReflectionSettings reflectionSettings;
			reflectionSettings.maxSteps = 32u;
			reflectionSettings.stepLength = 0.35f;
			reflectionSettings.hitTolerance = 0.02f;
			reflectionSettings.thickness = 0.1f;
			reflectionSettings.maxDistance = 60.0f;
			hdr_->recordDepthHierarchy(target.depthImage().id() != 0u
				? target.depthImage().id() : deferredPass_->depthImageHandle());
			reflectionPass_.record(target.colorImageHandle(0),
				target.depthImage().id() != 0u ? target.depthImage().id() : deferredPass_->depthImageHandle(),
				normalImage,
				glm::inverse(canonicalViewProjection), glm::vec3(frame_.cameraPosition),
				reflectionSettings, reflectionTarget_->width(), reflectionTarget_->height(),
				reflectionTarget_->colorImage().id(), reflectionSurface_->colorImage().id(),
				reflectionSurface_->depthImage().id(),
				hdr_->depthHierarchyNearestImage(), hdr_->depthHierarchyLevels());
			waterOptions.reflectionTexture = reflectionTarget_->colorImage().id();
			waterOptions.reflectionStrength = 0.7f;
		}
		if (beforeWaterDraw) {
			beforeWaterDraw();
		}
		waterPass_.record(target, frame_, oceanPass_.displacementTexture(),
			oceanPass_.slopeTexture(), waterGridMesh_->view(*waterGridData_),
			waterGridRanges_.front(), waterOptions);
	};

	if (deferredEnabled_ && deferredPass_ && deferredPass_->isValid()) {
		std::vector<Lotte::Gfx::DeferredDraw> deferredDraws;
		deferredDraws.reserve(opaqueRefs.size());
		std::vector<Lotte::Gfx::ForwardPass::BatchDraw> deferredForwardOpaqueDraws;
		std::vector<Lotte::Gfx::ForwardPass::BatchDraw> deferredForwardInstOpaqueDraws;
		std::vector<Lotte::Gfx::ForwardPass::BatchDraw> deferredInstTransmissiveDraws;
		for (const VisibleRef& reference : opaqueRefs) {
			const MaterialDraw& draw = *draws_[reference.draw];
			const DrawItem& item = draw.items[reference.item];
			const bool toTransmission = draw.transmissive && useTransmissionTarget;
			const bool instancedItem = instancedPass_.isValid() && item.instances.isValid();
			Lotte::Gfx::ForwardPass::BatchDraw bd =
				makeForwardBatchDraw(draw, item, instancedItem, /*depthPrepassed=*/false);
			if (toTransmission) {
				bd.state.depth = draw.state.depth;
				if (instancedItem) {
					deferredInstTransmissiveDraws.push_back(std::move(bd));
				} else {
					transmissiveBatchDraws_.push_back(std::move(bd));
				}
				continue;
			}
			const bool gbufferEligible = Lotte::Gfx::isDeferredGBufferEligible(
				frame_, bd.surface, bd.materialSurface, bd.textures, ssdActive);
			if (!gbufferEligible) {
				if (instancedItem) {
					deferredForwardInstOpaqueDraws.push_back(std::move(bd));
				} else {
					deferredForwardOpaqueDraws.push_back(std::move(bd));
				}
				continue;
			}
			Lotte::Gfx::DeferredDraw dd;
			dd.mesh = bd.mesh;
			dd.range = item.range;
			if (instancedItem) {
				dd.instanceBuffer = item.instances.handle();
				dd.instanceCount = item.instances.count();
			} else {
				dd.range.instanceCount = 1u;
				dd.morph = item.uploadedMorph.get();
				dd.morphSet = item.morphTargets.get();
				dd.morphVertexBase = item.vertexBase;
			}
			dd.cull = draw.state.cull;
			dd.surface.baseColour = bd.surface.baseColour;
			dd.surface.mrEmissive = glm::fvec4(bd.surface.surfaceParameters.x,
				bd.surface.surfaceParameters.y, bd.surface.surfaceParameters.z,
				(bd.surface.flags.z != 0u) ? 1.0f : 0.0f);
			std::uint32_t dFlags = 0u;
			if ((bd.surface.flags.x & Lotte::Material::SurfaceConstants::UnlitFlag) != 0u)
				dFlags |= 1u;
			if ((bd.surface.flags.y & Lotte::Material::SurfaceConstants::AlphaTestFlag) != 0u)
				dFlags |= 2u;
			dd.surface.emissiveFlags = glm::fvec4(
				glm::vec3(bd.surface.emissive)
					* (bd.surface.emissive.w * Lotte::Material::EmissiveReferenceNits),
				float(dFlags));
			dd.surface.alphaCutoff = glm::fvec4(bd.surface.surfaceParameters.w, 0.0f, 0.0f, 0.0f);
			dd.baseColourTexture = bd.textures.baseColour;
			dd.metallicRoughnessTexture = bd.textures.metallicRoughness;
			dd.normalTexture = bd.textures.normal;
			dd.occlusionTexture = bd.textures.occlusion;
			dd.emissiveTexture = bd.textures.emissive;
			deferredDraws.push_back(dd);
		}
		deferredHasTransmissiveDraws_ =
			!transmissiveBatchDraws_.empty() || !deferredInstTransmissiveDraws.empty();
		deferredPass_->recordGeometry(deferredDraws, camera, true);

		Lotte::Gfx::DeferredLightingSettings lSettings;
		lSettings.camera = camera;
		lSettings.sun.directional.direction = glm::vec3(frame_.lightDirection);
		lSettings.sun.directional.colour = glm::vec3(frame_.lightColour);
		lSettings.sun.ambient = glm::vec3(frame_.ambient);
		lSettings.clearColor = glm::vec3(0.12f, 0.16f, 0.24f);
		lSettings.shadows = Lotte::Gfx::DeferredShadowInputs::fromFrame(
			frame_,
			cascadeShadowAtlas_.isValid() ? cascadeShadowAtlas_.depthImage() : Kld::HandleId { 0 },
			spotShadowTarget_.isValid() ? spotShadowTarget_.depthImage().id() : Kld::HandleId { 0 },
			pointShadowAtlas_.isValid() ? pointShadowAtlas_.depthImage().id() : Kld::HandleId { 0 });
		lSettings.environment = Lotte::Gfx::DeferredEnvironmentInputs::fromFrame(
			frame_,
			skyCube_.id(),
			(environmentIbl_ && iblPrefilter_) ? iblPrefilter_->irradianceTexture() : Kld::HandleId { 0 },
			(environmentIbl_ && iblPrefilter_) ? iblPrefilter_->prefilteredTexture() : Kld::HandleId { 0 },
			(environmentIbl_ && iblPrefilter_) ? iblPrefilter_->brdfLutTexture() : Kld::HandleId { 0 },
			skybox_.isValid() && skyCube_.id() != 0);
		std::vector<Lotte::Material::PunctualLight> punctuals;
		std::vector<Lotte::Gfx::LightBounds> lightBounds;
		const std::uint32_t lightCount = lights_.count.x;
		punctuals.reserve(lightCount);
		lightBounds.reserve(lightCount);
		for (std::uint32_t i = 0u; i < lightCount; ++i) {
			Lotte::Material::PunctualLight pl;
			pl.position = glm::vec3(lights_.positionRange[i]);
			pl.intensity = lights_.positionRange[i].w;
			pl.colour = glm::vec3(lights_.colourIntensity[i]);
			pl.range = lights_.colourIntensity[i].w;
			pl.kind = lights_.directionKind[i].w > 0.5f
				? Lotte::Material::LightKind::Spot : Lotte::Material::LightKind::Point;
			pl.direction = glm::vec3(lights_.directionKind[i]);
			pl.innerConeRadians = std::acos(std::clamp(lights_.cone[i].x, -1.0f, 1.0f));
			pl.outerConeRadians = std::acos(std::clamp(lights_.cone[i].y, -1.0f, 1.0f));
			punctuals.push_back(pl);
			const float ext = (pl.range > 0.0f ? pl.range : 8.0f) * 1.05f + 0.05f;
			lightBounds.push_back(Lotte::Gfx::LightBounds {
				pl.position - glm::vec3(ext), pl.position + glm::vec3(ext) });
		}
		lSettings.punctualLights = punctuals;
		lSettings.areaLights = Lotte::Gfx::DeferredAreaLightUniforms::fromLights(lights_);
		Lotte::Gfx::ClusterLightLists clusterLists;
		if (!punctuals.empty()) {
			lSettings.clusterGrid.x = 16;
			lSettings.clusterGrid.y = 8;
			lSettings.clusterGrid.z = 24;
			lSettings.clusterGrid.depthRange = Elv::Util::ClipDepthRange::ZeroToOne;
			lSettings.clusterGrid.slices = Lotte::Gfx::ClusterSliceDistribution::Logarithmic;
			lSettings.clusterGrid.nearPlane = nearPlane_;
			lSettings.clusterGrid.farPlane = farPlane_;
			clusterLists = Lotte::Gfx::assignLightsToClusters(
				lSettings.clusterGrid, lightBounds, canonicalViewProjection,
				Lotte::Gfx::MaxPunctualLights);
			if (clusterLists.totalDropped() == 0u) {
				lSettings.clusterLists = &clusterLists;
			}
		}
		deferredPass_->recordLighting(lSettings);
		deferredLitImage_ = deferredPass_->litImageHandle();

		const bool deferredWboitActive = wboit_ && deferredWboit_ && deferredWboit_->isValid()
			&& deferredWboit_->hasEmit();
		const bool hasPreWaterOverlay = !deferredForwardOpaqueDraws.empty()
			|| !deferredForwardInstOpaqueDraws.empty()
			|| (!deferredWboitActive && !transparentRefs.empty())
			|| grassActive;
		if (hasPreWaterOverlay) {
			deferredPass_->recordPrepareForwardOverlay();
			if (!deferredForwardOpaqueDraws.empty()) {
				pass_.recordBatch(deferredPass_->litTarget(), frame_, deferredForwardOpaqueDraws,
					cascadeShadowHandles, noClearOptions);
			}
			if (!deferredForwardInstOpaqueDraws.empty() && instancedPass_.isValid()) {
				instancedPass_.recordBatch(deferredPass_->litTarget(), frame_,
					deferredForwardInstOpaqueDraws, cascadeShadowHandles, noClearOptions);
			}
			if (!deferredWboitActive && !transparentRefs.empty()) {
				recordTransparentForward(deferredPass_->litTarget());
			}
			recordGrassOverlay(deferredPass_->litTarget());
			deferredPass_->recordPreparePostResolve();
		}
		if (!transmissiveBatchDraws_.empty() && useTransmissionTarget) {
			pass_.recordBatch(hdr_->transmissionSurfaceTarget(), frame_, transmissiveBatchDraws_,
				cascadeShadowHandles, noClearOptions);
		}
		if (!deferredInstTransmissiveDraws.empty() && useTransmissionTarget && instancedPass_.isValid()) {
			instancedPass_.recordBatch(hdr_->transmissionSurfaceTarget(), frame_,
				deferredInstTransmissiveDraws, cascadeShadowHandles, noClearOptions);
		}
		if (waterActive) {
			recordWaterOverlay(deferredPass_->litTarget(), deferredPass_->normalImageHandle(),
				[this]() { deferredPass_->recordPrepareForwardOverlay(); });
			deferredPass_->recordPreparePostResolve();
		}
		if (deferredWboitActive && !transparentRefs.empty()) {
			deferredWboit_->setLayerSeed(animFrame_);
			deferredWboit_->setWeightRange(
				Lotte::Material::WboitWeightRange { nearPlane_, farPlane_ }, camera_->forward());
			std::vector<Lotte::Gfx::WboitEmitDraw> emits;
			emits.reserve(transparentRefs.size());
			for (const VisibleRef& reference : transparentRefs) {
				const MaterialDraw& draw = *draws_[reference.draw];
				const DrawItem& item = draw.items[reference.item];
				Lotte::Gfx::WboitEmitDraw emit;
				emit.mesh = draw.uploaded->view(*draw.mesh);
				emit.range = item.range;
				emit.range.instanceCount = 1u;
				emit.surface = draw.surface;
				emit.baseColourTexture = handleFor(draw.textures.baseColour);
				emit.metallicRoughnessTexture = handleFor(draw.textures.metallicRoughness);
				emit.cull = draw.state.cull;
				emits.push_back(emit);
			}
			deferredWboit_->recordEmit(frame_, emits);
			deferredWboit_->record(deferredPass_->litImageHandle());
			deferredLitImage_ = deferredWboit_->resultImage();
		}
		if (profileEnabled_) {
			profOpaqueDraws_ = deferredDraws.size() + deferredForwardOpaqueDraws.size()
				+ deferredForwardInstOpaqueDraws.size() + transmissiveBatchDraws_.size()
				+ deferredInstTransmissiveDraws.size();
			profCoreOpaqueDraws_ = 0u;
			profTranspDraws_ = transparentRefs.size();
			profCoreTranspDraws_ = 0u;
			profForwardMs_ += msBetween(forwardCpuStart, ProfClock::now());
		}
		writeProfStamp(6u);
		writeProfStamp(7u);
		writeProfStamp(8u);
		return;
	}

	// Batched opaque forward passes (Core-PBR draws use lean `lambert_core*.frag`, or opt-in `SpirvAsm` graphs).
	if (!graphStaticDraws_.empty() && coreOpaquePass_.isValid()) {
		for (std::size_t i = 0u; i < graphStaticDraws_.size(); ++i) {
			graphStaticDraws_[i].graphMaterial = &graphStaticInstances_[graphStaticInstIndices_[i]];
		}
		std::sort(graphStaticDraws_.begin(), graphStaticDraws_.end(),
			[](const auto& a, const auto& b) {
				const std::uint64_t ha = a.graphMaterial->compiled->topologyHash;
				const std::uint64_t hb = b.graphMaterial->compiled->topologyHash;
				if (ha != hb) {
					return ha < hb;
				}
				return static_cast<int>(a.state.cull) < static_cast<int>(b.state.cull);
			});
		coreOpaquePass_.recordGraphBatch(hdr_->sceneTarget(), frame_, graphStaticDraws_,
			cascadeShadowHandles, noClearOptions);
	}
	if (!graphInstDraws_.empty() && coreInstancedOpaquePass_.isValid()) {
		for (std::size_t i = 0u; i < graphInstDraws_.size(); ++i) {
			graphInstDraws_[i].graphMaterial = &graphInstInstances_[graphInstInstIndices_[i]];
		}
		std::sort(graphInstDraws_.begin(), graphInstDraws_.end(),
			[](const auto& a, const auto& b) {
				const std::uint64_t ha = a.graphMaterial->compiled->topologyHash;
				const std::uint64_t hb = b.graphMaterial->compiled->topologyHash;
				if (ha != hb) {
					return ha < hb;
				}
				return static_cast<int>(a.state.cull) < static_cast<int>(b.state.cull);
			});
		coreInstancedOpaquePass_.recordGraphBatch(hdr_->sceneTarget(), frame_, graphInstDraws_,
			cascadeShadowHandles, noClearOptions);
	}
	if (!coreEarlyZOpaqueBatchDraws_.empty() && coreOpaquePass_.isValid()) {
		coreOpaquePass_.recordBatch(hdr_->sceneTarget(), frame_, coreEarlyZOpaqueBatchDraws_,
			cascadeShadowHandles, noClearOptions);
	}
	if (!earlyZOpaqueBatchDraws_.empty() && opaquePass_.isValid()) {
		opaquePass_.recordBatch(hdr_->sceneTarget(), frame_, earlyZOpaqueBatchDraws_,
			cascadeShadowHandles, noClearOptions);
	}
	if (!coreInstEarlyZOpaqueBatchDraws_.empty() && coreInstancedOpaquePass_.isValid()) {
		coreInstancedOpaquePass_.recordBatch(hdr_->sceneTarget(), frame_, coreInstEarlyZOpaqueBatchDraws_,
			cascadeShadowHandles, noClearOptions);
	}
	if (!instEarlyZOpaqueBatchDraws_.empty() && instancedOpaquePass_.isValid()) {
		instancedOpaquePass_.recordBatch(hdr_->sceneTarget(), frame_, instEarlyZOpaqueBatchDraws_,
			cascadeShadowHandles, noClearOptions);
	}
	if (!coreOpaqueBatchDraws_.empty() && corePass_.isValid()) {
		corePass_.recordBatch(hdr_->sceneTarget(), frame_, coreOpaqueBatchDraws_,
			cascadeShadowHandles, noClearOptions);
	}
	if (!opaqueBatchDraws_.empty()) {
		pass_.recordBatch(hdr_->sceneTarget(), frame_, opaqueBatchDraws_,
			cascadeShadowHandles, noClearOptions);
	}
	if (!coreInstOpaqueBatchDraws_.empty() && coreInstancedPass_.isValid()) {
		coreInstancedPass_.recordBatch(hdr_->sceneTarget(), frame_, coreInstOpaqueBatchDraws_,
			cascadeShadowHandles, noClearOptions);
	}
	if (!instOpaqueBatchDraws_.empty() && instancedPass_.isValid()) {
		instancedPass_.recordBatch(hdr_->sceneTarget(), frame_, instOpaqueBatchDraws_,
			cascadeShadowHandles, noClearOptions);
	}
	if (!transmissiveBatchDraws_.empty() && useTransmissionTarget) {
		pass_.recordBatch(hdr_->transmissionSurfaceTarget(), frame_, transmissiveBatchDraws_,
			cascadeShadowHandles, noClearOptions);
	}
	writeProfStamp(6u);
	// Record the GPU Hi-Z chain and mip-level occlusion trace over the opaque depth buffer when
	// explicitly opted in (`bHiZOcclusion`). Disabled by default because `OpReadBuffer` stalls the
	// GPU pipeline mid-frame; Early-Z from the depth prepass already culls occluded pixels.
	if (hiZOcclusion_ && hiZConsumer_ && hiZConsumer_->isValid() && !hiZCandidateBounds_.empty()
			&& hdr_->depthHierarchyFarthestImage() != 0u) {
		hdr_->recordDepthHierarchy(hdr_->sceneTarget().depthImage().id());
		hiZConsumer_->recordHierarchy(commands, canonicalViewProjection,
			hdr_->depthHierarchyFarthestImage(), hdr_->sceneTarget().width(),
			hdr_->sceneTarget().height(), hdr_->depthHierarchyLevels(),
			hiZCandidateBounds_, Lotte::Gfx::DepthPolarity::ZeroIsNear,
			Elv::Util::ClipDepthRange::ZeroToOne, !context_->resources().conventions().yDown());
	}
	writeProfStamp(7u);
	previousOcclusionEye_ = eye;
	previousOcclusionForward_ = camera_->forward();
	previousOcclusionPoseValid_ = true;
	if (wboitActive) {
		// Advance the stochastic layer seed per frame; with more than one layer the noise pattern
		// changes every frame and a temporal resolve averages the layers to full coverage.
		hdr_->wboit().setLayerSeed(animFrame_);
		// The depth weight is normalised over the camera's own view-depth range, so the weight curve
		// scales with the scene instead of hitting its floor ten world units out.
		hdr_->wboit().setWeightRange(Lotte::Material::WboitWeightRange { nearPlane_, farPlane_ },
			camera_->forward());
		// The caller's queue run: the transparent list goes through the emit stage (which clears
		// each layer's target and draws it once with the additive-colour / multiplicative-alpha
		// blend state), and nothing is blended into the scene target here.
		std::vector<Lotte::Gfx::WboitEmitDraw> emits;
		emits.reserve(transparentRefs.size());
		const auto handleFor = [this](Euph::Asset::AssetId asset) -> Kld::HandleId {
			if (asset == 0)
				return 0;
			const std::optional<Kld::HandleId> handle = gpuStreamer_.handle(asset);
			return handle ? *handle : 0;
		};
		for (const VisibleRef& reference : transparentRefs) {
			if (reference.draw >= draws_.size())
				continue;
			const MaterialDraw& draw = *draws_[reference.draw];
			if (!draw.drawable || !draw.uploaded || !draw.uploaded->isValid()
				|| reference.item >= draw.items.size())
				continue;
			const DrawItem& item = draw.items[reference.item];
			if (!animationsActive
				&& Elv::Util::classify(frustum, item.bounds) == Elv::Util::Visibility::Outside)
				continue;
			Lotte::Gfx::WboitEmitDraw emit;
			emit.mesh = draw.uploaded->view(*draw.mesh);
			emit.range = item.range;
			// One draw per item: an instanced item emits its base geometry once, because the
			// emit stage's vertex module is `lambert.vert` (the instanced shadow/emit module is
			// a separate item).
			emit.range.instanceCount = 1u;
			emit.surface = draw.surface;
			emit.baseColourTexture = handleFor(draw.textures.baseColour);
			emit.metallicRoughnessTexture = handleFor(draw.textures.metallicRoughness);
			emit.cull = draw.state.cull;
			if (proceduralReady_) {
				const Lotte::Gfx::MaterialTextureHandles procedural =
					proceduralTextures_.handles();
				emit.baseColourTexture = procedural.baseColour;
				emit.metallicRoughnessTexture = procedural.metallicRoughness;
				emit.surface.baseColour =
					glm::fvec4(1.0f, 1.0f, 1.0f, emit.surface.baseColour.a);
				emit.surface.surfaceParameters.x = 1.0f;
				emit.surface.surfaceParameters.y = 1.0f;
				emit.surface.surfaceParameters.z = 1.0f;
			}
			emits.push_back(emit);
		}
		// Empty still records the clear, so a frame with no transparent geometry cannot keep
		// last frame's accumulation or revealage.
		hdr_->wboit().recordEmit(frame_, emits);
	} else {
		recordTransparentForward(hdr_->sceneTarget());
	}
	recordGrassOverlay(hdr_->sceneTarget());
	recordWaterOverlay(hdr_->sceneTarget(), hdr_->sceneTarget().colorImage(1).id(), {});
	// A low visible count is the signature of either a near-plane fill or a culling error.
	const std::uint32_t drawnItems = static_cast<std::uint32_t>(
		opaqueRefs.size() + transparentRefs.size());
	// Report it once per episode with the camera position so the log can distinguish them.
	if (drawnItems <= 2) {
		if (!lowVisibilityLogged_) {
			lowVisibilityLogged_ = true;
			Sandbox::log("Cull: only %u visible primitive(s), camera %.2f %.2f %.2f", drawnItems,
				double(camera_->position.x), double(camera_->position.y),
				double(camera_->position.z));
		}
	} else {
		lowVisibilityLogged_ = false;
	}
	(void)drawnItems;
	writeProfStamp(8u);
	if (profileEnabled_) {
		profForwardMs_ += msBetween(forwardCpuStart, ProfClock::now());
	}
	};

	// The frame graph's compiled order drives the three renderer-owned passes. The HDR chain's
	// internal bloom/tonemap/AA order is its own compiled plan; this graph is the outer frame.
	const auto recordPost = [&] {
	const auto postCpuStart = profileEnabled_ ? ProfClock::now() : ProfClock::time_point {};
	// Selection outline: draw the selected item's visible fragments into the mask target
	// (depth-tested against the scene depth). Clear once on deselection and skip both the mask
	// clear pass and the full-screen composite dispatch while nothing is selected.
	if (hdr_ && hdr_->outline().isValid()) {
		std::vector<Lotte::Gfx::OutlineDraw> outlineDraws;
		if (selectedDraw_ < draws_.size()) {
			const MaterialDraw& selected = *draws_[selectedDraw_];
			if (selected.drawable && selected.uploaded && selected.uploaded->isValid()
				&& selectedItem_ < selected.items.size()) {
				const DrawItem& item = selected.items[selectedItem_];
				Lotte::Gfx::OutlineDraw outlineDraw;
				outlineDraw.mesh = selected.uploaded->view(*selected.mesh);
				outlineDraw.range = item.range;
				outlineDraw.instances = item.instances.isValid() ? &item.instances : nullptr;
				outlineDraws.push_back(outlineDraw);
			}
		}
		if (!outlineDraws.empty()) {
			hdr_->outline().recordMask(frame_, outlineDraws);
			outlineMaskPopulated_ = true;
			hdr_->setOutlineActive(true);
		} else {
			if (outlineMaskPopulated_) {
				hdr_->outline().recordMask(frame_, outlineDraws);
				outlineMaskPopulated_ = false;
			}
			hdr_->setOutlineActive(false);
		}
	}
	// The scene pass may have left a material cull mode behind. The post chain's fullscreen
	// triangle/quad must not be culled, and its targets have no depth attachment: reset both
	// fixed-function states before the resolve.
	Kld::OpSetRasterizerState raster {};
	raster.cullMode = Kld::CullMode::NoCulling;
	raster.frontFace = context_->resources().conventions().frontFace(
		Kld::FrontFace::CounterClockwise);
	raster.polygonMode = Kld::PolygonMode::Fill;
	commands.push({ Kld::Opcode::SetRasterizerState,
		{ .opSetRasterizerState = raster } });
	// The post chain's targets have no depth attachment. The scene pass left depth testing enabled;
	// a fullscreen resolve with depth test on and no depth buffer draws nothing on several backends.
	Kld::OpSetDepthStencilState depthOff {};
	depthOff.depthTestEnabled = false;
	depthOff.depthWriteEnabled = false;
	depthOff.depthCompare = Kld::CompareOp::AlwaysPass;
	depthOff.stencilTestEnabled = false;
	commands.push({ Kld::Opcode::SetDepthStencilState,
		{ .opSetDepthStencilState = depthOff } });
	Kld::OpSetBlendState opaquePost {};
	opaquePost.enabled = false;
	opaquePost.srcColor = Kld::BlendFactor::One;
	opaquePost.dstColor = Kld::BlendFactor::Zero;
	opaquePost.colorOp = Kld::BlendOp::Add;
	opaquePost.srcAlpha = Kld::BlendFactor::One;
	opaquePost.dstAlpha = Kld::BlendFactor::Zero;
	opaquePost.alphaOp = Kld::BlendOp::Add;
	opaquePost.colorWriteMask = std::uint8_t(Kld::COLOR_WRITE_ALL);
	opaquePost.alphaToCoverage = false;
	opaquePost.logicalOpEnabled = false;
	commands.push({ Kld::Opcode::SetBlendState, { .opSetBlendState = opaquePost } });

	// Bloom -> ACES/tonemap -> AA, from the linear scene target into the display target that the GUI
	// root presents. `bLensFlare` adds one screen light sprite (projected from a world point just
	// off the view axis) through the resolved ScreenFlare list.
	std::vector<Lotte::Gfx::ScreenFlare> screenFlares;
	if (lensFlareEnabled_ && camera_ != nullptr) {
		Lotte::Gfx::LensFlare flare;
		flare.worldPosition = camera_->position + camera_->forward() * 10.0f
			+ camera_->right() * 2.5f + camera_->up() * 1.25f;
		flare.worldSize = 1.2f;
		flare.colour = glm::fvec3(1.0f, 0.78f, 0.45f);
		const std::array<Lotte::Gfx::LensFlare, 1> sprites { flare };
		screenFlares = Lotte::Gfx::resolveScreenFlares(sprites, canonicalViewProjection,
			glm::fvec2(float(target_.width()), float(target_.height())), nullptr);
	}
	hdr_->setTransmissionActive(deferredEnabled_
		? deferredHasTransmissiveDraws_
		: !transmissiveBatchDraws_.empty());
	if (deferredEnabled_ && deferredPass_ && deferredPass_->isValid()) {
		Lotte::Gfx::HdrSceneInputs inputs;
		inputs.colour = deferredLitImage_ != 0u ? deferredLitImage_ : deferredPass_->litImageHandle();
		inputs.depth = deferredPass_->depthImageHandle();
		inputs.normal = deferredPass_->normalImageHandle();
		inputs.ambient = deferredPass_->ambientImageHandle();
		inputs.surface = 0u;
		hdr_->resolveWithInputs(inputs, grade_, target_, 0, glm::inverse(canonicalViewProjection),
			glm::vec3(frame_.cameraPosition), previousCanonicalViewProjection_, 0, 0.0f,
			screenFlares);
	} else {
		hdr_->resolve(grade_, target_, 0, glm::inverse(canonicalViewProjection),
			glm::vec3(frame_.cameraPosition), previousCanonicalViewProjection_, 0, 0.0f,
			screenFlares);
	}
	if (autoExposure_) {
		// The HUD readout: one 1x1 read of the state image the adapt dispatch just wrote
		// (`HdrChain::recordExposureReadback`), decoded into `exposureState_` by the callback.
		hdr_->recordExposureReadback(commands, &GltfSceneView::onExposureReadback,
			&exposureState_);
	}
	previousCanonicalViewProjection_ = unjitteredCanonicalViewProjection;
	writeProfStamp(13u);
	if (profileEnabled_) {
		profPostMs_ += msBetween(postCpuStart, ProfClock::now());
	}
	};

	const std::span<const std::uint32_t> order = frameGraph_.executionOrder();
	if (order.empty()) {
		recordShadow();
		recordScene();
		recordPost();
	} else {
		for (const std::uint32_t pass : order) {
			if (pass >= frameGraph_.passes().size())
				continue;
			const std::string& name = frameGraph_.passes()[pass].name;
			if (name == "shadow")
				recordShadow();
			else if (name == "scene")
				recordScene();
			else if (name == "post")
				recordPost();
		}
	}
	if (profileEnabled_) {
		++profCpuSamples_;
		++profileFrameCount_;
	}
}

} // namespace Sandbox
