#include <Lotte/GFX/LteVertexFormat.hpp>
#include <algorithm>
#include <array>
#include <string_view>

namespace Lotte {
namespace Gfx {

namespace {

/**
 * @brief Byte size of one component of a primitive type.
 * @param kind `Kld::TYPE_*` bits of the type.
 * @return Bytes per component, `0` for an unknown kind.
 */
std::uint32_t componentSize(std::uint8_t kind) noexcept
{
	switch (kind) {
	case Kld::TYPE_FLOAT:
	case Kld::TYPE_UINT:
	case Kld::TYPE_SINT:
		return 4;
	case Kld::TYPE_HALF_FLOAT:
	case Kld::TYPE_USHORT:
	case Kld::TYPE_SSHORT:
		return 2;
	case Kld::TYPE_DOUBLE:
		return 8;
	case Kld::TYPE_UBYTE:
	case Kld::TYPE_SBYTE:
		return 1;
	default:
		return 0;
	}
}

/// @brief Alignment every attribute offset is rounded up to.
constexpr std::size_t kAttributeAlignment = 4;

} // namespace

std::uint32_t primitiveTypeSize(Kld::PrimitiveType type)
{
	const auto bits = static_cast<std::uint8_t>(type);
	const std::uint32_t width = bits & Kld::SIZE_MASK;
	const std::uint32_t component = componentSize(bits & Kld::TYPE_MASK);
	return width * component;
}

Kld::PrimitiveType defaultChannelFormat(VertexChannel channel)
{
	switch (channel) {
	case VertexChannel::Position:
	case VertexChannel::Normal:
		return Kld::F32x3;
	case VertexChannel::Tangent:
		return Kld::F32x4;
	case VertexChannel::Bitangent:
		return Kld::F32x3;
	case VertexChannel::Colour0:
	case VertexChannel::Colour1:
	case VertexChannel::Colour2:
	case VertexChannel::Colour3:
		return Kld::UN8x4;
	case VertexChannel::Joints0:
	case VertexChannel::Joints1:
		return Kld::U8x4;
	case VertexChannel::Weights0:
	case VertexChannel::Weights1:
		return Kld::UN8x4;
	case VertexChannel::Custom0:
	case VertexChannel::Custom1:
	case VertexChannel::Custom2:
	case VertexChannel::Custom3:
		return Kld::F32x4;
	default:
		return Kld::F32x2;
	}
}

std::string_view channelSemanticName(VertexChannel channel)
{
	switch (channel) {
	case VertexChannel::Position:
		return "POSITION";
	case VertexChannel::Normal:
		return "NORMAL";
	case VertexChannel::Tangent:
		return "TANGENT";
	case VertexChannel::Bitangent:
		return "BITANGENT";
	case VertexChannel::Colour0:
	case VertexChannel::Colour1:
	case VertexChannel::Colour2:
	case VertexChannel::Colour3:
		return "COLOR";
	case VertexChannel::Joints0:
	case VertexChannel::Joints1:
		return "JOINTS";
	case VertexChannel::Weights0:
	case VertexChannel::Weights1:
		return "WEIGHTS";
	case VertexChannel::Custom0:
	case VertexChannel::Custom1:
	case VertexChannel::Custom2:
	case VertexChannel::Custom3:
		return "CUSTOM";
	default:
		return "TEXCOORD";
	}
}

std::uint32_t channelSemanticIndex(VertexChannel channel)
{
	switch (channel) {
	case VertexChannel::Position:
	case VertexChannel::Normal:
	case VertexChannel::Tangent:
	case VertexChannel::Bitangent:
		return 0;
	case VertexChannel::Colour0:
		return 0;
	case VertexChannel::Colour1:
		return 1;
	case VertexChannel::Colour2:
		return 2;
	case VertexChannel::Colour3:
		return 3;
	case VertexChannel::Joints0:
	case VertexChannel::Weights0:
		return 0;
	case VertexChannel::Joints1:
	case VertexChannel::Weights1:
		return 1;
	case VertexChannel::Custom0:
		return 0;
	case VertexChannel::Custom1:
		return 1;
	case VertexChannel::Custom2:
		return 2;
	case VertexChannel::Custom3:
		return 3;
	default:
		return static_cast<std::uint32_t>(channel) - static_cast<std::uint32_t>(VertexChannel::TexCoord0);
	}
}

std::string_view channelName(VertexChannel channel)
{
	static constexpr std::string_view kNames[VertexChannelCount] {
		"position", "normal",  "tangent",  "bitangent", "colour0",  "colour1",
		"colour2",  "colour3", "texCoord0", "texCoord1", "texCoord2", "texCoord3",
		"texCoord4", "texCoord5", "texCoord6", "texCoord7", "joints0",  "weights0",
		"joints1",  "weights1", "custom0",  "custom1",   "custom2",   "custom3"
	};
	const auto index = static_cast<std::size_t>(channel);
	return index < VertexChannelCount ? kNames[index] : std::string_view {};
}

bool channelFromSemantic(std::string_view semantic, std::uint32_t index, VertexChannel& channel)
{
	if (semantic == "POSITION") {
		channel = VertexChannel::Position;
		return true;
	}
	if (semantic == "NORMAL") {
		channel = VertexChannel::Normal;
		return true;
	}
	if (semantic == "TANGENT") {
		channel = VertexChannel::Tangent;
		return true;
	}
	if (semantic == "BITANGENT") {
		channel = VertexChannel::Bitangent;
		return true;
	}
	if (semantic == "COLOR" && index < 4) {
		channel = static_cast<VertexChannel>(static_cast<std::uint8_t>(VertexChannel::Colour0)
											 + index);
		return true;
	}
	if (semantic == "TEXCOORD" && index < 8) {
		channel = static_cast<VertexChannel>(static_cast<std::uint8_t>(VertexChannel::TexCoord0)
											 + index);
		return true;
	}
	if (semantic == "JOINTS" && index < 2) {
		channel = static_cast<VertexChannel>(static_cast<std::uint8_t>(VertexChannel::Joints0)
											 + index * 2);
		return true;
	}
	if (semantic == "WEIGHTS" && index < 2) {
		channel = static_cast<VertexChannel>(static_cast<std::uint8_t>(VertexChannel::Weights0)
											 + index * 2);
		return true;
	}
	if (semantic == "CUSTOM" && index < 4) {
		channel = static_cast<VertexChannel>(static_cast<std::uint8_t>(VertexChannel::Custom0)
											 + index);
		return true;
	}
	return false;
}

VertexLayout::VertexLayout(std::vector<Kld::AttributeDescriptor> attributes)
	: entries(std::move(attributes))
{
	rebind();
}

VertexLayout::VertexLayout(const VertexLayout& other)
	: entries(other.entries)
{
	rebind();
}

VertexLayout& VertexLayout::operator=(const VertexLayout& other)
{
	if (this != &other) {
		entries = other.entries;
		rebind();
	}
	return *this;
}

VertexLayout::VertexLayout(VertexLayout&& other) noexcept
	: entries(std::move(other.entries))
{
	rebind();
}

VertexLayout& VertexLayout::operator=(VertexLayout&& other) noexcept
{
	if (this != &other) {
		entries = std::move(other.entries);
		rebind();
	}
	return *this;
}

void VertexLayout::rebind() noexcept
{
	description.descriptors = entries;
	std::size_t stride = 0;
	std::size_t instanceStride = 0;
	for (const Kld::AttributeDescriptor& attribute : entries) {
		const std::size_t end = attribute.offset + primitiveTypeSize(attribute.type);
		if (attribute.step == Kld::VertexStepMode::Instance) {
			instanceStride = std::max(instanceStride, end);
		} else {
			stride = std::max(stride, end);
		}
	}
	description.stride = (stride + (kAttributeAlignment - 1)) & ~(kAttributeAlignment - 1);
	description.instanceStride =
		(instanceStride + (kAttributeAlignment - 1)) & ~(kAttributeAlignment - 1);
}

VertexLayoutBuilder& VertexLayoutBuilder::with(VertexChannel channel)
{
	return with(channel, defaultChannelFormat(channel));
}

VertexLayoutBuilder& VertexLayoutBuilder::with(VertexChannel channel,
											   Kld::PrimitiveType format)
{
	for (std::pair<VertexChannel, Kld::PrimitiveType>& entry : channels) {
		if (entry.first == channel) {
			entry.second = format;
			return *this;
		}
	}
	channels.emplace_back(channel, format);
	return *this;
}

VertexLayoutBuilder& VertexLayoutBuilder::withInstance(VertexChannel channel)
{
	return withInstance(channel, defaultChannelFormat(channel));
}

VertexLayoutBuilder& VertexLayoutBuilder::withInstance(VertexChannel channel,
													   Kld::PrimitiveType format)
{
	for (std::pair<VertexChannel, Kld::PrimitiveType>& entry : instanceChannels) {
		if (entry.first == channel) {
			entry.second = format;
			return *this;
		}
	}
	instanceChannels.emplace_back(channel, format);
	return *this;
}

VertexLayoutBuilder& VertexLayoutBuilder::without(VertexChannel channel)
{
	channels.erase(std::remove_if(channels.begin(), channels.end(),
								  [channel](const auto& entry) { return entry.first == channel; }),
				   channels.end());
	return *this;
}

bool VertexLayoutBuilder::contains(VertexChannel channel) const
{
	return std::any_of(channels.begin(), channels.end(),
					   [channel](const auto& entry) { return entry.first == channel; });
}

bool VertexLayoutBuilder::containsInstance(VertexChannel channel) const
{
	return std::any_of(instanceChannels.begin(), instanceChannels.end(),
					   [channel](const auto& entry) { return entry.first == channel; });
}

VertexLayout VertexLayoutBuilder::build() const
{
	std::array<Kld::PrimitiveType, VertexChannelCount> formats {};
	formats.fill(Kld::PrimitiveType::INVALID);
	for (const auto& entry : channels)
		formats[static_cast<std::size_t>(entry.first)] = entry.second;

	std::vector<Kld::AttributeDescriptor> attributes;
	attributes.reserve(channels.size() + instanceChannels.size());
	std::size_t offset = 0;
	for (std::size_t index = 0; index < VertexChannelCount; ++index) {
		const Kld::PrimitiveType format = formats[index];
		if (format == Kld::PrimitiveType::INVALID)
			continue;
		const auto channel = static_cast<VertexChannel>(index);
		Kld::AttributeDescriptor attribute {};
		attribute.SemanticName = channelSemanticName(channel);
		attribute.SemanticIndex = channelSemanticIndex(channel);
		attribute.type = format;
		attribute.offset = offset;
		attributes.push_back(attribute);
		offset += primitiveTypeSize(format);
		offset = (offset + (kAttributeAlignment - 1)) & ~(kAttributeAlignment - 1);
	}

	// The per-instance stream is appended after every per-vertex attribute: locations are
	// descriptor indices, and an instance channel's offset starts again at 0 in its own record.
	std::array<Kld::PrimitiveType, VertexChannelCount> instanceFormats {};
	instanceFormats.fill(Kld::PrimitiveType::INVALID);
	for (const auto& entry : instanceChannels)
		instanceFormats[static_cast<std::size_t>(entry.first)] = entry.second;
	std::size_t instanceOffset = 0;
	for (std::size_t index = 0; index < VertexChannelCount; ++index) {
		const Kld::PrimitiveType format = instanceFormats[index];
		if (format == Kld::PrimitiveType::INVALID)
			continue;
		const auto channel = static_cast<VertexChannel>(index);
		Kld::AttributeDescriptor attribute {};
		attribute.SemanticName = channelSemanticName(channel);
		attribute.SemanticIndex = channelSemanticIndex(channel);
		attribute.type = format;
		attribute.offset = instanceOffset;
		attribute.step = Kld::VertexStepMode::Instance;
		attributes.push_back(attribute);
		instanceOffset += primitiveTypeSize(format);
		instanceOffset = (instanceOffset + (kAttributeAlignment - 1)) & ~(kAttributeAlignment - 1);
	}
	return VertexLayout(std::move(attributes));
}

} // namespace Gfx
} // namespace Lotte

