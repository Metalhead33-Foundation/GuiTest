#include <Lotte/Asset/LteGltfMesh.hpp>
#include <algorithm>
#include <cstring>
#include <span>
#include <string>
#include <utility>

namespace Lotte {
namespace Asset {

namespace {

/// @brief Components per element of an accessor shape.
std::uint32_t shapeWidth(AccessorShape shape) noexcept
{
	switch (shape) {
	case AccessorShape::Vec2:
		return 2;
	case AccessorShape::Vec3:
		return 3;
	case AccessorShape::Vec4:
		return 4;
	case AccessorShape::Mat2:
		return 4;
	case AccessorShape::Mat3:
		return 9;
	case AccessorShape::Mat4:
		return 16;
	case AccessorShape::Scalar:
	default:
		return 1;
	}
}

/** @brief Byte size of one component of an accessor component type. */
std::uint32_t componentSize(AccessorComponent component) noexcept
{
	switch (component) {
	case AccessorComponent::Int8:
	case AccessorComponent::Uint8:
		return 1;
	case AccessorComponent::Int16:
	case AccessorComponent::Uint16:
		return 2;
	case AccessorComponent::Uint32:
	case AccessorComponent::Float:
	default:
		return 4;
	}
}

/** @brief The Kaldi format that reads one accessor component exactly. */
Kld::PrimitiveType accessorType(const GltfAccessor& accessor) noexcept
{
	const auto width = shapeWidth(accessor.shape);
	std::uint8_t bits = static_cast<std::uint8_t>(width & 0x07u);
	switch (accessor.component) {
	case AccessorComponent::Int8:
		bits |= Kld::TYPE_SBYTE;
		break;
	case AccessorComponent::Uint8:
		bits |= Kld::TYPE_UBYTE;
		break;
	case AccessorComponent::Int16:
		bits |= Kld::TYPE_SSHORT;
		break;
	case AccessorComponent::Uint16:
		bits |= Kld::TYPE_USHORT;
		break;
	case AccessorComponent::Uint32:
		bits |= Kld::TYPE_UINT;
		break;
	case AccessorComponent::Float:
	default:
		bits |= Kld::TYPE_FLOAT;
		break;
	}
	if (accessor.normalized && accessor.component != AccessorComponent::Float)
		bits |= Kld::IS_NORMALIZED;
	return static_cast<Kld::PrimitiveType>(bits);
}

/**
 * @brief Locates one element of one accessor in the retained buffer bytes.
 * @param asset Document that owns the accessor.
 * @param accessor Accessor to read.
 * @param element Element index inside the accessor.
 * @param error Receives a reason when the element cannot be located.
 * @return A pointer to the element, or `nullptr`.
 */
const Gfx::MeshByte* elementPointer(const GltfAsset& asset, const GltfAccessor& accessor,
									std::uint32_t element, std::string& error)
{
	if (accessor.bufferView == Material::NoIndex || accessor.bufferView >= asset.bufferViews.size()) {
		error = "an accessor has no buffer view";
		return nullptr;
	}
	const GltfBufferView& view = asset.bufferViews[accessor.bufferView];
	if (view.buffer >= asset.buffers.size() || asset.buffers[view.buffer].empty()) {
		error = "the buffer of an accessor was not loaded";
		return nullptr;
	}
	// Sized from the shape, not from a Kaldi format: a Mat4 accessor (an inverse bind matrix)
	// is sixteen components and has no single PrimitiveType.
	const std::uint32_t elementSize
		= shapeWidth(accessor.shape) * componentSize(accessor.component);
	if (elementSize == 0) {
		error = "an accessor has an unsupported format";
		return nullptr;
	}
	const std::uint64_t stride = view.hasByteStride ? view.byteStride : elementSize;
	const std::uint64_t offset = view.byteOffset + accessor.byteOffset
		+ std::uint64_t(element) * stride;
	const std::vector<std::byte>& buffer = asset.buffers[view.buffer];
	if (offset + elementSize > buffer.size()) {
		error = "an accessor reads past the end of its buffer";
		return nullptr;
	}
	return buffer.data() + offset;
}

/**
 * @brief Maps one glTF attribute stream onto a channel.
 * @param stream Stream to map.
 * @param channel Receives the channel.
 * @return True when the stream is a channel this builder supports.
 */
bool channelOf(const VertexStream& stream, Gfx::VertexChannel& channel) noexcept
{
	switch (stream.semantic) {
	case VertexSemantic::Position:
		channel = Gfx::VertexChannel::Position;
		return true;
	case VertexSemantic::Normal:
		channel = Gfx::VertexChannel::Normal;
		return true;
	case VertexSemantic::Tangent:
		channel = Gfx::VertexChannel::Tangent;
		return true;
	case VertexSemantic::Colour:
		if (stream.set >= 4)
			return false;
		channel = static_cast<Gfx::VertexChannel>(
			static_cast<std::uint8_t>(Gfx::VertexChannel::Colour0) + stream.set);
		return true;
	case VertexSemantic::TexCoord:
		if (stream.set >= 8)
			return false;
		channel = static_cast<Gfx::VertexChannel>(
			static_cast<std::uint8_t>(Gfx::VertexChannel::TexCoord0) + stream.set);
		return true;
	case VertexSemantic::Joints:
		if (stream.set >= 2)
			return false;
		channel = static_cast<Gfx::VertexChannel>(
			static_cast<std::uint8_t>(Gfx::VertexChannel::Joints0) + stream.set * 2);
		return true;
	case VertexSemantic::Weights:
		if (stream.set >= 2)
			return false;
		channel = static_cast<Gfx::VertexChannel>(
			static_cast<std::uint8_t>(Gfx::VertexChannel::Weights0) + stream.set * 2);
		return true;
	case VertexSemantic::Custom:
	default:
		return false;
	}
}

/** @brief The storage format a channel uses, from the options. */
Kld::PrimitiveType formatOf(Gfx::VertexChannel channel, const GltfMeshOptions& options) noexcept
{
	switch (channel) {
	case Gfx::VertexChannel::Position:
		return options.positionFormat;
	case Gfx::VertexChannel::Normal:
		return options.normalFormat;
	case Gfx::VertexChannel::Tangent:
		return options.tangentFormat;
	case Gfx::VertexChannel::Joints0:
	case Gfx::VertexChannel::Joints1:
		return options.jointsFormat;
	case Gfx::VertexChannel::Weights0:
	case Gfx::VertexChannel::Weights1:
		return options.weightsFormat;
	default:
		break;
	}
	if (channel >= Gfx::VertexChannel::Colour0 && channel <= Gfx::VertexChannel::Colour3)
		return options.colourFormat;
	return options.texCoordFormat;
}

} // namespace

std::optional<Gfx::MeshData> buildPrimitive(const GltfAsset& asset, std::uint32_t meshIndex,
										   std::uint32_t primitiveIndex,
										   const GltfMeshOptions& options, std::string* error)
{
	const auto fail = [error](std::string message) -> std::optional<Gfx::MeshData> {
		if (error)
			*error = std::move(message);
		return std::nullopt;
	};

	if (meshIndex >= asset.meshes.size())
		return fail("the mesh index is out of range");
	const GltfMesh& mesh = asset.meshes[meshIndex];
	if (primitiveIndex >= mesh.primitives.size())
		return fail("the primitive index is out of range");
	if (!asset.hasBuffers())
		return fail("the asset's buffer bytes were not retained; nothing can be read");

	const GltfPrimitive& primitive = mesh.primitives[primitiveIndex];
	std::string problem;
	Gfx::VertexLayoutBuilder builder;
	std::vector<std::pair<VertexStream, Gfx::VertexChannel>> streams;
	std::uint32_t positionAccessor = Material::NoIndex;
	for (const VertexStream& stream : primitive.attributes) {
		Gfx::VertexChannel channel = Gfx::VertexChannel::Position;
		if (!channelOf(stream, channel))
			continue;
		const bool skinned = channel == Gfx::VertexChannel::Joints0
			|| channel == Gfx::VertexChannel::Joints1
			|| channel == Gfx::VertexChannel::Weights0
			|| channel == Gfx::VertexChannel::Weights1;
		if (skinned && !options.includeSkinning)
			continue;
		if ((channel == Gfx::VertexChannel::Tangent
			 || channel == Gfx::VertexChannel::Bitangent)
			&& !options.includeTangents)
			continue;
		if (stream.accessor >= asset.accessors.size()) {
			if (error)
				*error = "a primitive names an accessor that does not exist";
			return std::nullopt;
		}
		builder.with(channel, formatOf(channel, options));
		streams.emplace_back(stream, channel);
		if (channel == Gfx::VertexChannel::Position)
			positionAccessor = stream.accessor;
	}
	if (positionAccessor == Material::NoIndex)
		return fail("the primitive has no POSITION attribute");

	const GltfAccessor& positions = asset.accessors[positionAccessor];
	Gfx::MeshData data(builder.build());
	data.setName(mesh.name + "#" + std::to_string(primitiveIndex));

	float scratch[16] {};
	std::span<float> scratchSpan(scratch, 16);
	std::span<const float> scratchConst(scratch, 16);
	for (std::uint32_t vertex = 0; vertex < positions.count; ++vertex) {
		const std::uint32_t index = data.pushVertex();
		for (const auto& [stream, channel] : streams) {
			const GltfAccessor& accessor = asset.accessors[stream.accessor];
			if (vertex >= accessor.count)
				continue;
			const Gfx::MeshByte* source = elementPointer(asset, accessor, vertex, problem);
			if (!source) {
				if (error)
					*error = std::move(problem);
				return std::nullopt;
			}
			std::size_t components
				= Gfx::readAttribute(source, accessorType(accessor), scratchSpan);
			// glTF allows COLOR_0 to be VEC3; the vertex layout stores RGBA8, so give the missing
			// fourth component the glTF default alpha of 1 instead of rejecting the whole channel.
			if (components == 3 && channel >= Gfx::VertexChannel::Colour0
				&& channel <= Gfx::VertexChannel::Colour3) {
				scratch[3] = 1.0f;
				components = 4;
			}
			if (components != 0)
				data.setVertexChannel(index, channel, scratchConst.first(components));
		}
	}

	const auto indexAt = [&](const GltfAccessor& accessor, std::uint32_t element,
							 std::uint32_t& value) {
		const Gfx::MeshByte* source = elementPointer(asset, accessor, element, problem);
		if (!source)
			return false;
		switch (accessor.component) {
		case AccessorComponent::Uint8:
			value = std::to_integer<std::uint8_t>(*source);
			return true;
		case AccessorComponent::Int8:
			value = static_cast<std::uint32_t>(
				std::max(0, static_cast<int>(std::to_integer<std::int8_t>(*source))));
			return true;
		case AccessorComponent::Uint16: {
			std::uint16_t narrow = 0;
			std::memcpy(&narrow, source, 2);
			value = narrow;
			return true;
		}
		case AccessorComponent::Int16: {
			std::int16_t narrow = 0;
			std::memcpy(&narrow, source, 2);
			value = static_cast<std::uint32_t>(std::max(0, static_cast<int>(narrow)));
			return true;
		}
		case AccessorComponent::Uint32:
		case AccessorComponent::Float:
		default: {
			std::uint32_t wide = 0;
			std::memcpy(&wide, source, 4);
			value = wide;
			return true;
		}
		}
	};

	if (primitive.indices != Material::NoIndex) {
		if (primitive.indices >= asset.accessors.size())
			return fail("the primitive names an index accessor that does not exist");
		const GltfAccessor& indices = asset.accessors[primitive.indices];
		for (std::uint32_t element = 0; element < indices.count; ++element) {
			std::uint32_t value = 0;
			if (!indexAt(indices, element, value)) {
				if (error)
					*error = std::move(problem);
				return std::nullopt;
			}
			data.pushIndex(value);
		}
	} else {
		for (std::uint32_t vertex = 0; vertex < positions.count; ++vertex)
			data.pushIndex(vertex);
	}

	Gfx::MeshSubmesh submesh;
	submesh.material = primitive.material;
	submesh.indexOffset = 0;
	submesh.indexCount = data.indexCount();
	submesh.vertexOffset = 0;
	data.addSubmesh(submesh);
	return data;
}

bool buildMorphTargetSet(const GltfAsset& asset, std::uint32_t meshIndex,
		std::uint32_t primitiveIndex, Gfx::MorphTargetSet& output,
		std::string* error)
{
	output = Gfx::MorphTargetSet {};
	const auto fail = [&](std::string message) {
		if (error)
			*error = std::move(message);
		output = Gfx::MorphTargetSet {};
		return false;
	};
	if (meshIndex >= asset.meshes.size())
		return fail("the mesh index is out of range");
	const GltfMesh& mesh = asset.meshes[meshIndex];
	if (primitiveIndex >= mesh.primitives.size())
		return fail("the primitive index is out of range");
	if (!asset.hasBuffers())
		return fail("the asset's buffer bytes were not retained; nothing can be read");
	const GltfPrimitive& primitive = mesh.primitives[primitiveIndex];
	if (primitive.targets.empty())
		return true;

	std::uint32_t vertexCount = 0;
	for (const VertexStream& stream : primitive.attributes) {
		if (stream.semantic != VertexSemantic::Position)
			continue;
		if (stream.accessor >= asset.accessors.size())
			return fail("the primitive's POSITION names an accessor that does not exist");
		vertexCount = asset.accessors[stream.accessor].count;
		break;
	}
	if (vertexCount == 0)
		return fail("the primitive has no POSITION accessor for its morph targets");
	output.setVertexCount(vertexCount);

	float scratch[16] {};
	std::span<float> scratchSpan(scratch, 16);
	std::string problem;
	for (std::size_t targetIndex = 0; targetIndex < primitive.targets.size(); ++targetIndex) {
		const GltfMorphTarget& source = primitive.targets[targetIndex];
		Gfx::MorphTarget target;
		for (const VertexStream& stream : source.attributes) {
			if (stream.accessor >= asset.accessors.size())
				return fail("a morph target names an accessor that does not exist");
			const GltfAccessor& accessor = asset.accessors[stream.accessor];
			if (accessor.shape != AccessorShape::Vec3)
				continue;
			if (accessor.count < vertexCount)
				return fail("a morph target accessor has fewer entries than the base mesh");
			std::vector<glm::fvec3>* destination = nullptr;
			switch (stream.semantic) {
			case VertexSemantic::Position: destination = &target.positions; break;
			case VertexSemantic::Normal: destination = &target.normals; break;
			case VertexSemantic::Tangent: destination = &target.tangents; break;
			default: continue;
			}
			destination->reserve(vertexCount);
			for (std::uint32_t vertex = 0; vertex < vertexCount; ++vertex) {
				const Gfx::MeshByte* element = elementPointer(asset, accessor, vertex, problem);
				if (!element)
					return fail(problem);
				scratch[0] = scratch[1] = scratch[2] = 0.0f;
				if (Gfx::readAttribute(element, accessorType(accessor), scratchSpan) != 3u)
					return fail("a morph target accessor could not be decoded as F32x3");
				destination->emplace_back(scratch[0], scratch[1], scratch[2]);
			}
		}
		const float defaultWeight
			= targetIndex < mesh.weights.size() ? mesh.weights[targetIndex] : 0.0f;
		target.name = source.name;
		// glTF puts no range on a morph weight; the derived range covers `[0, 1]` and the
		// authored default, so the source's weight is never clamped away on import.
		target.minWeight = std::min(0.0f, defaultWeight);
		target.maxWeight = std::max(1.0f, defaultWeight);
		if (!output.addTarget(std::move(target), defaultWeight))
			return fail("a morph target's deltas do not match the base vertex count");
	}
	return true;
}

std::vector<Gfx::MeshData> buildMesh(const GltfAsset& asset, std::uint32_t meshIndex,
									 const GltfMeshOptions& options, std::string* error)
{
	std::vector<Gfx::MeshData> meshes;
	if (meshIndex >= asset.meshes.size()) {
		if (error)
			*error = "the mesh index is out of range";
		return meshes;
	}
	const GltfMesh& mesh = asset.meshes[meshIndex];
	meshes.reserve(mesh.primitives.size());
	for (std::uint32_t primitive = 0; primitive < mesh.primitives.size(); ++primitive) {
		std::optional<Gfx::MeshData> built
			= buildPrimitive(asset, meshIndex, primitive, options, error);
		if (!built)
			return {};
		meshes.push_back(std::move(*built));
	}
	return meshes;
}

std::vector<Gfx::MeshData> buildMeshes(const GltfAsset& asset, const GltfMeshOptions& options,
									   std::string* error)
{
	std::vector<Gfx::MeshData> meshes;
	for (std::uint32_t meshIndex = 0; meshIndex < asset.meshes.size(); ++meshIndex) {
		std::vector<Gfx::MeshData> built = buildMesh(asset, meshIndex, options, error);
		if (built.empty() && !asset.meshes[meshIndex].primitives.empty())
			return {};
		for (Gfx::MeshData& mesh : built)
			meshes.push_back(std::move(mesh));
	}
	return meshes;
}

bool readFloatAccessor(const GltfAsset& asset, std::uint32_t accessorIndex,
							  std::vector<float>& output, std::string* error)
{
	output.clear();
	const auto fail = [error](std::string message) {
		if (error)
			*error = std::move(message);
		return false;
	};
	if (accessorIndex >= asset.accessors.size())
		return fail("the accessor index is out of range");
	if (!asset.hasBuffers())
		return fail("the asset's buffer bytes were not retained; nothing can be read");
	const GltfAccessor& accessor = asset.accessors[accessorIndex];
	const std::uint32_t width = shapeWidth(accessor.shape);
	if (width == 0 || width > 16u)
		return fail("the accessor's shape cannot be read as floats");
	output.resize(static_cast<std::size_t>(accessor.count) * width);
	float scratch[16] {};
	std::span<float> scratchSpan(scratch, 16);
	std::string problem;
	for (std::uint32_t element = 0; element < accessor.count; ++element) {
		const Gfx::MeshByte* source = elementPointer(asset, accessor, element, problem);
		if (!source)
			return fail(problem);
		if (Gfx::readAttribute(source, accessorType(accessor), scratchSpan) != width)
			return fail("the accessor could not be decoded as floats");
		for (std::uint32_t lane = 0; lane < width; ++lane)
			output[static_cast<std::size_t>(element) * width + lane] = scratch[lane];
	}
	return true;
}

bool readInverseBindMatrices(const GltfAsset& asset, std::uint32_t skinIndex,
 std::vector<glm::mat4>& output, std::string* error)
{
const auto fail = [error](std::string message) {
if (error)
*error = std::move(message);
return false;
};
if (skinIndex >= asset.skins.size())
return fail("the skin index is out of range");
const GltfSkin& skin = asset.skins[skinIndex];
const std::size_t joints = skin.joints.size();
output.assign(joints, glm::mat4(1.0f));
if (skin.inverseBindMatrices == Material::NoIndex)
return true;
if (skin.inverseBindMatrices >= asset.accessors.size())
return fail("the skin names an inverse bind accessor that does not exist");
const GltfAccessor& bindMatrices = asset.accessors[skin.inverseBindMatrices];
if (bindMatrices.shape != AccessorShape::Mat4)
return fail("the inverse bind accessor is not a matrix accessor");
if (bindMatrices.count < joints)
return fail("the inverse bind accessor has fewer matrices than the skin has joints");

std::string problem;
for (std::size_t joint = 0; joint < joints; ++joint) {
const Gfx::MeshByte* source = elementPointer(asset, bindMatrices,
 static_cast<std::uint32_t>(joint),
 problem);
if (!source) {
if (error)
*error = std::move(problem);
return false;
}
// One column at a time: the accessor's sixteen components are four Vec4 reads,
		// which is the shape a Kaldi PrimitiveType can express.
		GltfAccessor columnAccessor = bindMatrices;
		columnAccessor.shape = AccessorShape::Vec4;
		const Kld::PrimitiveType columnType = accessorType(columnAccessor);
		const std::uint32_t columnBytes = componentSize(bindMatrices.component) * 4;
		float column[4] {};
		for (std::uint32_t index = 0; index < 4; ++index) {
			if (Gfx::readAttribute(source + index * columnBytes, columnType, column) != 4)
				return fail("an inverse bind matrix could not be read");
			for (std::uint32_t row = 0; row < 4; ++row)
				output[joint][static_cast<glm::length_t>(index)]
							 [static_cast<glm::length_t>(row)] = column[row];
		}
	}
	return true;
}

bool buildSkinPalette(const GltfAsset& asset, std::uint32_t skinIndex,
					  std::span<const glm::mat4> jointWorldTransforms,
					  Gfx::SkinPalette& palette, std::string* error)
{
	if (skinIndex >= asset.skins.size()) {
		if (error)
			*error = "the skin index is out of range";
		return false;
	}
	const std::size_t joints = asset.skins[skinIndex].joints.size();
	if (jointWorldTransforms.size() < joints) {
		if (error)
			*error = "fewer joint transforms were supplied than the skin has joints";
		return false;
	}
	std::vector<glm::mat4> inverseBinds;
	if (!readInverseBindMatrices(asset, skinIndex, inverseBinds, error))
		return false;
	palette.resize(static_cast<std::uint32_t>(joints));
	for (std::size_t joint = 0; joint < joints; ++joint)
		palette.setJoint(static_cast<std::uint32_t>(joint), jointWorldTransforms[joint],
						 inverseBinds[joint]);
	return true;
}

} // namespace Asset
} // namespace Lotte
