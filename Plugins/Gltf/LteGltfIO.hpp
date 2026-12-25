#ifndef LTEGLTFIO_HPP
#define LTEGLTFIO_HPP
/**
 * @file LteGltfIO.hpp
 * @brief glTF 2.0 import: materials, textures, samplers, geometry metadata, cameras, skins,
 *        scenes - converted into Lotte's own structs.
 *
 * glTF is the *oracle* for Lotte's asset vocabulary: its material model is what
 * [`LteMaterialModel.hpp`](../../Lib/Lotte/Material/LteMaterialModel.hpp) describes, its geometry shapes
 * what a mesh import has to answer, and its scene graph is the parent-child transform tree
 * the renderer walks. Lotte therefore does not invent a parallel set of structures - it
 * imports into the ones it already has and keeps the glTF-specific parts (accessor
 * metadata, primitive topology, node children) as import-side structs that a mesh builder
 * consumes.
 *
 * @section lte_gltf_dependency fastgltf is a temporary, private dependency
 *
 * The parser is [fastgltf](https://github.com/spnda/fastgltf), linked into this plugin as a
 * static library; Lotte links neither fastgltf nor simdjson nor simdutf. Two rules bound it:
 *
 * - **No fastgltf type appears in this header.** `fastgltf` is included by the `.cpp` and
 *   nowhere else, so a future replacement (our own parser, a different library) changes one
 *   translation unit and no caller.
 * - **Nothing downstream sees JSON.** The result is a @ref Lotte::Asset::GltfAsset - structs,
 *   enums and indices. That is the rule
 *   [`docs/PROCEDURAL.md`](../../docs/PROCEDURAL.md) §1 states.
 *
 * @section lte_gltf_versions Versions
 *
 * glTF **2.0** is imported completely at this layer. glTF **1.0** is detected, named and
 * rejected with `GltfImportStatus::UnsupportedVersion` - 1.0 describes materials through
 * `technique`/`values` uniform dictionaries and `KHR_materials_common`, which is a different
 * material model rather than a dialect of 2.0, and fastgltf - like every current loader -
 * refuses it. The up-conversion table (which 1.0 field means what in the model) lives in
 * [`docs/graphics/MATERIALS.md`](../../docs/graphics/MATERIALS.md) §6, together with the
 * reason no JSON reader lives in this library.
 *
 * @section lte_gltf_animations Animations: channel metadata, keyframes by accessor
 *
 * A glTF animation's channel table is imported - target node, path, interpolation mode and the
 * input/output accessor indices - while the keyframe bytes stay in the document's buffers. That
 * split is deliberate: external `.bin` files are attached by the caller after the JSON parse, so
 * this layer could not read the bytes at conversion time even if it wanted to. A consumer samples
 * the accessors through `GltfAsset::accessors` and `GltfAsset::buffers`. Skinning is still
 * deferred; the plan for hard-skin data is in
 * [`docs/graphics/MATERIALS.md`](../../docs/graphics/MATERIALS.md) §7.
 *
 * @section lte_gltf_instancing Instancing
 *
 * `EXT_mesh_gpu_instancing` is a node extension: a node carries
 * @ref Lotte::Asset::GltfNode::instanced when the asset uses it, and
 * @ref Lotte::Asset::GltfNode::instancing names the `TRANSLATION`, `ROTATION` and `SCALE`
 * accessors (or `NoIndex` for the attributes the document omits). The bytes stay in the
 * document's buffers like every other accessor: a consumer reads them through
 * `GltfAsset::accessors`/`buffers` and composes one `T * R * S` matrix per instance - the
 * count is the count of any present accessor. Batching and the instanced draw itself are the
 * mesh builder's and the pass' business, not the importer's.
 */
#include <Lotte/LotteLib.hpp>
#include <Gltf/GltfLib.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>
#include <Lotte/Material/LteLighting.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Asset {

/** @brief How far an import got. */
enum class GltfImportStatus : std::uint8_t {
	Ok,                  ///< The document was imported.
	EmptyInput,          ///< The byte span was empty.
	InvalidContainer,    ///< Neither JSON glTF nor a GLB container.
	UnsupportedVersion,  ///< The document is not glTF 2.0.
	UnsupportedExtension,///< A required extension has no implementation in this build.
	ParseError           ///< fastgltf refused the document; see the message.
};

/** @brief A version number as written in `asset.version`. */
struct GltfVersion {
	/// @brief Major version; `2` for the supported dialect.
	std::uint32_t major = 0;
	/// @brief Minor version.
	std::uint32_t minor = 0;

	/// @brief True when the document is glTF 2.x.
	[[nodiscard]] bool isSupported() const noexcept { return major == 2; }
};

/** @brief The result of one import: a status, a message and the asset. */
struct GltfImportResult;

/** @brief Where an image's bytes live. */
enum class GltfImageSource : std::uint8_t {
	BufferView, ///< Inside a buffer view of this file (GLB or embedded).
	File,       ///< An external file relative to the document.
	Uri         ///< A URI that is not a plain relative path (data URIs are decoded).
};

/** @brief One image reference; the bytes are loaded by the image layer, not here. */
struct GltfImage {
	/// @brief Where to read the bytes from.
	GltfImageSource source = GltfImageSource::File;
	/// @brief Buffer view holding the bytes, for @ref GltfImageSource::BufferView.
	std::uint32_t bufferView = Material::NoIndex;
	/// @brief File path or URI, for the other two sources.
	std::string uri;
	/// @brief Declared MIME type (`image/png`, `image/jpeg`, ...).
	std::string mimeType;
	/// @brief Image name from the document, empty when absent.
	std::string name;
};

/** @brief One texture: an image plus the sampler that reads it. */
struct GltfTexture {
	/// @brief Index into @ref GltfAsset::images, or @ref Material::NoIndex.
	std::uint32_t image = Material::NoIndex;
	/// @brief Index into @ref GltfAsset::samplers, or @ref Material::NoIndex for the
	///        glTF default sampler.
	std::uint32_t sampler = Material::NoIndex;
	/// @brief Texture name from the document, empty when absent.
	std::string name;
};

/** @brief Element type of an accessor's components. */
enum class AccessorComponent : std::uint8_t {
	Int8,   ///< `BYTE`
	Uint8,  ///< `UNSIGNED_BYTE`
	Int16,  ///< `SHORT`
	Uint16, ///< `UNSIGNED_SHORT`
	Uint32, ///< `UNSIGNED_INT`
	Float   ///< `FLOAT`
};

/** @brief Element shape of an accessor. */
enum class AccessorShape : std::uint8_t {
	Scalar, ///< One component.
	Vec2,   ///< Two components.
	Vec3,   ///< Three components.
	Vec4,   ///< Four components.
	Mat2,   ///< Four components, column major.
	Mat3,   ///< Nine components, column major.
	Mat4    ///< Sixteen components, column major.
};

/**
 * @brief Accessor metadata: what is where, not the bytes themselves.
 *
 * A glTF accessor is a typed view into a buffer view. The bytes stay in the buffer (or in
 * the GLB chunk); this struct answers the questions a mesh builder asks - how many
 * elements, of what shape and component width, from which buffer view and offset - and
 * carries the decoded bounds, because a caller that wants a bounding box should not have to
 * walk the data for it.
 */
struct GltfAccessor {
	/// @brief Element shape.
	AccessorShape shape = AccessorShape::Scalar;
	/// @brief Component type.
	AccessorComponent component = AccessorComponent::Float;
	/// @brief Number of elements.
	std::uint32_t count = 0;
	/// @brief Whether integer components are normalised to `[0, 1]` / `[-1, 1]`.
	bool normalized = false;
	/// @brief Buffer view holding the elements, or @ref Material::NoIndex for a
	///        zero-filled accessor.
	std::uint32_t bufferView = Material::NoIndex;
	/// @brief Byte offset of the first element inside the buffer view.
	std::uint64_t byteOffset = 0;
	/// @brief Lower bound of the elements, when the document declares one.
	glm::vec3 minimum { 0.0f, 0.0f, 0.0f };
	/// @brief Upper bound of the elements, when the document declares one.
	glm::vec3 maximum { 0.0f, 0.0f, 0.0f };
	/// @brief Whether @ref minimum and @ref maximum hold declared bounds.
	bool hasBounds = false;
};

/** @brief What one vertex attribute stream means. */
enum class VertexSemantic : std::uint8_t {
	Position, ///< `POSITION`
	Normal,   ///< `NORMAL`
	Tangent,  ///< `TANGENT`
	Colour,   ///< `COLOR_n`
	TexCoord, ///< `TEXCOORD_n`
	Joints,   ///< `JOINTS_n` (skinning)
	Weights,  ///< `WEIGHTS_n` (skinning)
	Custom    ///< Anything else; @ref VertexStream::name keeps the document's spelling.
};

/** @brief One attribute stream of one primitive. */
struct VertexStream {
	/// @brief What the stream means.
	VertexSemantic semantic = VertexSemantic::Custom;
	/// @brief Coordinate or colour set index (`TEXCOORD_1` is 1).
	std::uint32_t set = 0;
	/// @brief Index into @ref GltfAsset::accessors.
	std::uint32_t accessor = Material::NoIndex;
	/// @brief The document's spelling for a @ref VertexSemantic::Custom stream.
	std::string name;
};

/** @brief Primitive topology, glTF's seven modes. */
enum class PrimitiveTopology : std::uint8_t {
	Points,        ///< One vertex per point.
	Lines,         ///< Two vertices per line.
	LineLoop,      ///< A closed line strip.
	LineStrip,     ///< A connected line.
	Triangles,     ///< Three vertices per triangle.
	TriangleStrip, ///< A connected triangle strip.
	TriangleFan    ///< Triangles sharing the first vertex.
};

/** @brief One morph target's attribute deltas, in the document's attribute vocabulary. */
struct GltfMorphTarget {
	/// @brief Delta streams (`POSITION`, `NORMAL`, `TANGENT`) and their accessors.
	std::vector<VertexStream> attributes;
	/// @brief Target name: `mesh.extras.targetNames[i]`, empty when the document has none.
	///
	/// glTF has no place for the name in the target itself; the convention every exporter uses
	/// is the `targetNames` array on the mesh's `extras`. fastgltf does not decode `extras`, so
	/// the importer reads this one with the parser's extras callback.
	std::string name;
};

/** @brief One drawable part of a mesh. */
struct GltfPrimitive {
	/// @brief How the vertices form primitives.
	PrimitiveTopology topology = PrimitiveTopology::Triangles;
	/// @brief Index into @ref GltfAsset::materials, or @ref Material::NoIndex.
	std::uint32_t material = Material::NoIndex;
	/// @brief Index accessor, or @ref Material::NoIndex for a non-indexed primitive.
	std::uint32_t indices = Material::NoIndex;
	/// @brief Vertex attribute streams, in document order.
	std::vector<VertexStream> attributes;
	/// @brief Morph targets, in document order; empty when the primitive has none.
	std::vector<GltfMorphTarget> targets;
};

/** @brief One mesh: a list of primitives, each with its own material. */
struct GltfMesh {
	/// @brief Mesh name from the document, empty when absent.
	std::string name;
	/// @brief Primitive list.
	std::vector<GltfPrimitive> primitives;
	/// @brief Default morph weights, one per target; empty when the mesh declares none.
	std::vector<float> weights;
};

/** @brief Camera projection kind. */
enum class CameraKind : std::uint8_t {
	Perspective, ///< A perspective frustum.
	Orthographic ///< A parallel box.
};

/** @brief One camera, in the parameters the document declares. */
struct GltfCamera {
	/// @brief Projection kind; selects which fields are meaningful.
	CameraKind kind = CameraKind::Perspective;
	/// @brief Vertical field of view in radians (perspective).
	float yfov = 0.0f;
	/// @brief Aspect ratio; `0` means "derive it from the viewport" (perspective).
	float aspectRatio = 0.0f;
	/// @brief Near plane distance (both kinds).
	float znear = 0.0f;
	/// @brief Far plane distance; `0` means infinite (perspective).
	float zfar = 0.0f;
	/// @brief Horizontal magnification (orthographic).
	float xmag = 0.0f;
	/// @brief Vertical magnification (orthographic).
	float ymag = 0.0f;
	/// @brief Camera name from the document, empty when absent.
	std::string name;
};

/** @brief The punctual light types glTF's `KHR_lights_punctual` declares. */
enum class GltfLightKind : std::uint8_t {
	Directional, ///< Infinite-distance directional light.
	Point,       ///< Point light, attenuated by distance.
	Spot         ///< Cone-shaped light.
};

/** @brief One `KHR_lights_punctual` light, in the document's units. */
struct GltfLight {
	/// @brief Light type.
	GltfLightKind kind = GltfLightKind::Point;
	/// @brief Linear RGB colour.
	glm::vec3 colour { 1.0f };
	/// @brief Candela (point/spot) or lux (directional).
	float intensity = 1.0f;
	/**
	 * @brief The photometric unit @ref intensity is in, per `KHR_lights_punctual`.
	 * @return `Material::PhotometricUnit::Lux` for a directional light, `Candela` for a point or
	 *         a spot.
	 *
	 * The document already delivers photometric numbers (glTF's `intensity` is candela for
	 * punctual lights and lux for directional ones), so the import boundary does not rescale them:
	 * a caller hands the pair to `Material::photometricIntensity` (1:1 for lux and candela) and the
	 * renderer works in nits from there. This accessor is what makes that explicit instead of
	 * relying on the comment above.
	 */
	[[nodiscard]] Material::PhotometricUnit photometricUnit() const noexcept
	{
		return kind == GltfLightKind::Directional ? Material::PhotometricUnit::Lux
			: Material::PhotometricUnit::Candela;
	}
	/// @brief Cut-off range; `0` means infinite.
	float range = 0.0f;
	/// @brief Inner cone angle in radians (spot only).
	float innerConeRadians = 0.0f;
	/// @brief Outer cone angle in radians (spot only).
	float outerConeRadians = 0.0f;
	/// @brief Name from the document, empty when absent.
	std::string name;
};

/// @brief The `EXT_mesh_gpu_instancing` accessors of one node.
struct GltfInstancing {
	/// @brief Accessor of the per-instance translation (`TRANSLATION`, `VEC3`), or `NoIndex`.
	std::uint32_t translation = Material::NoIndex;
	/// @brief Accessor of the per-instance rotation (`ROTATION`, `VEC4` xyzw), or `NoIndex`.
	std::uint32_t rotation = Material::NoIndex;
	/// @brief Accessor of the per-instance scale (`SCALE`, `VEC3`), or `NoIndex`.
	std::uint32_t scale = Material::NoIndex;

	/// @brief True when at least one instancing attribute is present.
	[[nodiscard]] bool any() const noexcept
	{
		return translation != Material::NoIndex || rotation != Material::NoIndex
			|| scale != Material::NoIndex;
	}
};

/** @brief One node of the scene graph. */
struct GltfNode {
	/// @brief Node name from the document, empty when absent.
	std::string name;
	/// @brief Translation of the node's local transform.
	glm::vec3 translation { 0.0f, 0.0f, 0.0f };
	/// @brief Rotation of the node's local transform.
	glm::quat rotation { 1.0f, 0.0f, 0.0f, 0.0f };
	/// @brief Scale of the node's local transform.
	glm::vec3 scale { 1.0f, 1.0f, 1.0f };
	/// @brief Child node indices.
	std::vector<std::uint32_t> children;
	/// @brief Mesh drawn by this node, or @ref Material::NoIndex.
	std::uint32_t mesh = Material::NoIndex;
	/// @brief Camera attached to this node, or @ref Material::NoIndex.
	std::uint32_t camera = Material::NoIndex;
	/// @brief Punctual light attached to this node, or @ref Material::NoIndex.
	std::uint32_t light = Material::NoIndex;
	/// @brief Skin deforming this node's mesh, or @ref Material::NoIndex.
	std::uint32_t skin = Material::NoIndex;
	/// @brief Whether `EXT_mesh_gpu_instancing` supplies per-instance data for this node.
	bool instanced = false;
	/// @brief The accessors of the per-instance transform attributes (`instanced` is true when
	///        any of them exists).
	GltfInstancing instancing;
};

/** @brief One skin: the joint hierarchy a mesh is bound to. */
struct GltfSkin {
	/// @brief Name from the document, empty when absent.
	std::string name;
	/// @brief Node indices of the joints, in the order the joint matrices are indexed.
	std::vector<std::uint32_t> joints;
	/// @brief Root node of the skeleton, or @ref Material::NoIndex.
	std::uint32_t skeleton = Material::NoIndex;
	/// @brief Accessor holding the inverse bind matrices (a matrix per joint), or
	///        @ref Material::NoIndex when the document omits it.
	std::uint32_t inverseBindMatrices = Material::NoIndex;
};

/** @brief One scene: the roots of one node tree. */
struct GltfScene {
	/// @brief Name from the document, empty when absent.
	std::string name;
	/// @brief Root node indices.
	std::vector<std::uint32_t> roots;
};

/** @brief One buffer view: a typed slice of one buffer. */
struct GltfBufferView {
	/// @brief Index of the buffer this view belongs to.
	std::uint32_t buffer = Material::NoIndex;
	/// @brief Byte offset of the view inside its buffer.
	std::uint64_t byteOffset = 0;
	/// @brief Byte length of the view.
	std::uint64_t byteLength = 0;
	/// @brief Byte stride between elements, or `0` for tightly packed data.
	std::uint32_t byteStride = 0;

	/// @brief Whether the document declared an explicit byte stride.
	bool hasByteStride = false;
};

/** @brief What an animation contains, without its keyframe data. */
struct GltfAnimationSummary {
	/// @brief Name from the document, empty when absent.
	std::string name;
	/// @brief Number of animated channels (node plus path pairs).
	std::uint32_t channelCount = 0;
	/// @brief Number of keyframe samplers those channels share.
	std::uint32_t samplerCount = 0;
};

/** @brief Node property an animation channel drives. */
enum class GltfAnimationPath : std::uint8_t {
	Translation, ///< Local translation (`VEC3` output).
	Rotation,    ///< Local rotation quaternion (`VEC4` output, xyzw).
	Scale,       ///< Local scale (`VEC3` output).
	Weights      ///< Morph target weights (`SCALAR` outputs).
};

/** @brief How keyframes between two samples are combined. */
enum class GltfAnimationInterpolation : std::uint8_t {
	Linear,      ///< Linear (slerp for rotation).
	Step,        ///< Hold the previous sample.
	CubicSpline  ///< Cubic Hermite with in/out tangents (three outputs per input).
};

/** @brief One imported animation channel: what it drives and where its keyframes live. */
struct GltfAnimationChannel {
	/// @brief Target node index, or @ref Material::NoIndex for an unrecognised target.
	std::uint32_t node = Material::NoIndex;
	/// @brief Property of the node this channel writes.
	GltfAnimationPath path = GltfAnimationPath::Translation;
	/// @brief Interpolation between the keyframes.
	GltfAnimationInterpolation interpolation = GltfAnimationInterpolation::Linear;
	/// @brief Accessor holding the keyframe times (float scalars).
	std::uint32_t inputAccessor = Material::NoIndex;
	/// @brief Accessor holding the output values.
	std::uint32_t outputAccessor = Material::NoIndex;
};

/** @brief One imported animation clip; keyframe bytes remain in `GltfAsset::buffers`. */
struct GltfAnimationClip {
	/// @brief Name from the document, empty when absent.
	std::string name;
	/// @brief Channels this clip plays together.
	std::vector<GltfAnimationChannel> channels;
};

/**
 * @brief Everything one glTF 2.0 document gives Lotte.
 *
 * Indices follow the document: a material's texture bindings index @ref textures, a
 * texture indexes @ref images and @ref samplers, a primitive indexes @ref materials and
 * @ref accessors. Nothing is renumbered, so a log message that names document index 7 still
 * points at the same object after the import.
 */
struct GltfAsset {
	/// @brief Name of the asset: the file's stem, or the document's `generator` when empty.
	std::string name;
	/// @brief The `generator` string the document declares.
	std::string generator;
	/// @brief Every extension the document lists under `extensionsUsed`.
	std::vector<std::string> extensionsUsed;
	/// @brief Every extension the document lists under `extensionsRequired`.
	std::vector<std::string> extensionsRequired;
	/// @brief Materials, in the unified model.
	std::vector<Material::MaterialDescription> materials;
	/// @brief Punctual lights declared by `KHR_lights_punctual`.
	std::vector<GltfLight> lights;
	/// @brief Samplers, in the unified model.
	std::vector<Material::SamplerDescription> samplers;
	/// @brief Textures: image plus sampler.
	std::vector<GltfTexture> textures;
	/// @brief Images: where their bytes are.
	std::vector<GltfImage> images;
	/// @brief Accessors, index for index with the document.
	std::vector<GltfAccessor> accessors;
	/// @brief Buffer views, index for index with the document.
	std::vector<GltfBufferView> bufferViews;
	/// @brief Raw buffer bytes, index for index with the document.
	///
	/// Embedded buffers (GLB, data URIs) and external files the loader was asked to fetch are
	/// here; an external file it was not asked to fetch leaves its entry empty, and
	/// @ref hasBuffers answers whether the mesh builder can read accessors at all.
	std::vector<std::vector<std::byte>> buffers;
	/// @brief Meshes.
	std::vector<GltfMesh> meshes;
	/// @brief Cameras.
	std::vector<GltfCamera> cameras;
	/// @brief Scene graph nodes, index for index with the document.
	std::vector<GltfNode> nodes;
	/// @brief Skins.
	std::vector<GltfSkin> skins;
	/// @brief Scenes.
	std::vector<GltfScene> scenes;
	/// @brief Index of the default scene, or @ref Material::NoIndex.
	std::uint32_t defaultScene = Material::NoIndex;
	/// @brief Animation summaries for reporting.
	std::vector<GltfAnimationSummary> animations;
	/// @brief Imported animation channel tables; keyframe bytes stay in @ref buffers.
	std::vector<GltfAnimationClip> animationClips;

	/**
	 * @brief Says whether the asset contains geometry that needs skinning.
	 * @return True when at least one skin exists.
	 */
	[[nodiscard]] bool hasSkins() const noexcept { return !skins.empty(); }

	/**
	 * @brief Says whether the asset contains animations.
	 * @return True when at least one animation exists.
	 */
	[[nodiscard]] bool hasAnimations() const noexcept { return !animations.empty(); }

	/**
	 * @brief Says whether every buffer the document declares was loaded.
	 * @return True when @ref buffers holds bytes and none of them is empty.
	 */
	[[nodiscard]] bool hasBuffers() const noexcept
	{
		if (buffers.empty())
			return false;
		for (const std::vector<std::byte>& buffer : buffers) {
			if (buffer.empty())
				return false;
		}
		return true;
	}
};

/** @brief The result of one import: a status, a message and the asset. */
struct GltfImportResult {
	/// @brief What the import managed to do.
	GltfImportStatus status = GltfImportStatus::Ok;
	/// @brief Human-readable explanation; empty when @ref status is @ref GltfImportStatus::Ok.
	std::string message;
	/// @brief The converted asset; filled as far as @ref status allowed.
	GltfAsset asset;
	/// @brief The version the document declared.
	GltfVersion version;

	/**
	 * @brief True when the import succeeded.
	 * @return `status == GltfImportStatus::Ok`.
	 */
	[[nodiscard]] bool ok() const noexcept { return status == GltfImportStatus::Ok; }
};

/**
 * @brief Imports one glTF 2.0 document, JSON or GLB.
 * @param bytes Contents of a `.gltf` or `.glb` file.
 * @param nameHint Asset name to use when the document has no useful one.
 * @return The import result, status included.
 */
MH_GLTF_API GltfImportResult importGltf(std::span<const std::byte> bytes,
										 std::string_view nameHint = {});

/**
 * @brief Imports one glTF 2.0 file from disk, external buffers included.
 * @param path File to read; a `.gltf` may reference `.bin` files next to it.
 * @param nameHint Asset name; the file stem when empty.
 * @return The import result, with @ref GltfAsset::buffers filled when the sidecar files were
 *         readable.
 *
 * This is the entry point a real asset needs: a `.gltf` next to a `.bin` cannot be imported
 * from bytes alone, because the document names its buffer by a relative path. The bytes
 * overload stays for embedded documents (GLB, data URIs), which is what tests and tools use.
 */
MH_GLTF_API GltfImportResult importGltfFile(const std::filesystem::path& path,
											 std::string_view nameHint = {});

/**
 * @brief Imports one glTF 2.0 JSON document from text.
 * @param json The document.
 * @param nameHint Asset name to use when the document has no useful one.
 * @return The import result, status included.
 */
MH_GLTF_API GltfImportResult importGltfText(std::string_view json,
											 std::string_view nameHint = {});

/**
 * @brief Reads the version a document declares, without importing it.
 * @param bytes Contents of a `.gltf` or `.glb` file.
 * @return The declared version; `{0, 0}` when it cannot be read.
 */
MH_GLTF_API GltfVersion detectGltfVersion(std::span<const std::byte> bytes);

/**
 * @brief Reads the version a JSON document declares.
 * @param json The document.
 * @return The declared version; `{0, 0}` when it cannot be read.
 */
MH_GLTF_API GltfVersion detectGltfVersion(std::string_view json);

} // namespace Asset
} // namespace Lotte

#endif // LTEGLTFIO_HPP



