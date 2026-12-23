#ifndef LTEVERTEXFORMAT_HPP
#define LTEVERTEXFORMAT_HPP
/**
 * @file LteVertexFormat.hpp
 * @brief Vertex layouts as a *set of channels with formats*, not a struct per combination.
 *
 * A mesh import cannot know its vertex type at compile time. glTF gives up to eight texture
 * coordinate sets, four colour sets, joints and weights, tangents and bitangents, and a
 * custom semantic the format does not name; Assimp's `aiMesh` has the same shape
 * (`mTextureCoords[8]`, `mColors[8]`, `mTangents`, `mBitangents`, ...). Enumerating those
 * combinations as C++ structs is a permutation explosion - and every one of them would need
 * a hand-written `Kld::VertexDescriptor` next to it.
 *
 * The answer is the one Direct3D's Flexible Vertex Format found in 1996: name the *channels*
 * as bits, name the *storage* per channel, and let a builder emit the descriptor. Here the
 * storage vocabulary already exists - @ref Kld::PrimitiveType is itself a packed bitfield
 * (`SIZE_* | TYPE_* | IS_NORMALIZED`) - so this layer only has to answer three questions:
 *
 * 1. **Which channels?** A @ref Lotte::Gfx::VertexChannel set. The builder holds them in canonical order.
 * 2. **How is each stored?** One @ref Kld::PrimitiveType per channel, with a default per
 *    channel (position and normals `F32x3`, UVs `F32x2`, joints `U8x4`, weights `UN8x4`,
 *    colours `UN8x4`) that a caller overrides to pack - `F2x16` UVs and `UN8x4` colours are
 *    what a real pipeline ships.
 * 3. **Where does each land?** Byte offset and stride are computed, 4-byte aligned, in a
 *    **canonical order** (the order of @ref Lotte::Gfx::VertexChannel), so two layouts containing the
 *    same channels always agree.
 *
 * @section lte_vertex_format_locations Attribute locations are array positions
 *
 * Kaldi's backends address a vertex attribute by its **index in
 * `Kld::VertexDescriptor::descriptors`**, not by semantic name: `GlUtil.hpp` says so
 * explicitly, and the Direct3D input layout is the only consumer of
 * @ref Kld::AttributeDescriptor::SemanticName. A consequence worth stating: a channel's
 * location is its *rank among the present channels*, so dropping a channel shifts the ones
 * after it - which is why the canonical order is fixed here rather than left to insertion
 * order, and why a shader is authored for a layout (the pipeline cache keys on the layout
 * anyway).
 *
 * Per-instance channels (`withInstance()`) are appended after every per-vertex channel, in the
 * same canonical order, so a layout with N vertex channels and M instance channels puts the
 * instance attributes at locations N..N+M-1 and their offsets start again at 0 inside the
 * instance record. The builder records the two strides separately:
 * `VertexLayout::stride()`/`descriptor().stride` is the per-vertex stream (bound at vertex
 * binding 0), `VertexLayout::instanceStride()`/`descriptor().instanceStride` is the per-instance
 * stream (bound at vertex binding 1 with `OpBindVertexBuffer{ instanceDivisor = 1 }`).
 *
 * @section lte_vertex_format_custom What is deliberately *not* a channel
 *
 * The generic bits (`Custom0`-`Custom3`) exist so an importer can carry a stream this header
 * has no name for - a packed mask set, a pivot, a wind weight - without a new enum value per
 * project. Everything else stays out on purpose:
 *
 * - **No 10-10-10-2 / 11-11-10 packing.** Kaldi's @ref Kld::PrimitiveType has no packed
 *   normal format yet, and inventing one here would be a backend change disguised as a
 *   header. When it lands in Kaldi, one `with(channel, format)` call opts in.
 * - **No morph-target channels.** Morph targets are deferred (see
 *   [`docs/graphics/MATERIALS.md`](../../../docs/graphics/MATERIALS.md) §8.2). Per-instance channels
 *   *are* here: `Kld::VertexStepMode::Instance` makes a channel read the per-instance stream
 *   (vertex binding 1) with its own stride and a step rate of 1, which is `withInstance()` on the
 *   builder below.
 * - **No automatic stream splitting.** Kaldi models one vertex buffer per bind; when
 *   multi-stream descriptors exist, this builder grows a stream index per channel.
 */
#include <Lotte/LotteLib.hpp>
#include <Kaldi/KldVertexFormat.hpp>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief One vertex channel: what a slot carries, independent of how it is stored. */
enum class VertexChannel : std::uint8_t {
	Position,  ///< `POSITION`, object-space position.
	Normal,    ///< `NORMAL`, object-space normal.
	Tangent,   ///< `TANGENT`, `xyz` direction plus `w` handedness.
	Bitangent, ///< `BITANGENT`; usually derived in the shader (`cross(N, T) * w`) instead.
	Colour0,   ///< `COLOR_0`, vertex colour (RGBA).
	Colour1,   ///< `COLOR_1`.
	Colour2,   ///< `COLOR_2`.
	Colour3,   ///< `COLOR_3`.
	TexCoord0, ///< `TEXCOORD_0`.
	TexCoord1, ///< `TEXCOORD_1`.
	TexCoord2, ///< `TEXCOORD_2`.
	TexCoord3, ///< `TEXCOORD_3`.
	TexCoord4, ///< `TEXCOORD_4`.
	TexCoord5, ///< `TEXCOORD_5`.
	TexCoord6, ///< `TEXCOORD_6`.
	TexCoord7, ///< `TEXCOORD_7`.
	Joints0,   ///< `JOINTS_0`, four joint indices per vertex.
	Weights0,  ///< `WEIGHTS_0`, four joint weights per vertex.
	Joints1,   ///< `JOINTS_1`, the second influence set.
	Weights1,  ///< `WEIGHTS_1`, the second influence set.
	Custom0,   ///< A stream with no name in this header; the caller documents it.
	Custom1,   ///< See @ref VertexChannel::Custom0.
	Custom2,   ///< See @ref VertexChannel::Custom0.
	Custom3    ///< See @ref VertexChannel::Custom0.
};

/** @brief Number of distinct channels. */
inline constexpr std::size_t VertexChannelCount = 24;

/**
 * @brief The format a channel uses when a caller does not state one.
 * @param channel Channel to ask about.
 * @return Position and normals `F32x3`, tangents `F32x4`, UVs `F32x2`, colours `UN8x4`,
 *         joints `U8x4`, weights `UN8x4`, custom streams `F32x4`.
 */
MH_LOTTE_API Kld::PrimitiveType defaultChannelFormat(VertexChannel channel);

/**
 * @brief The Direct3D semantic name of a channel.
 * @param channel Channel to ask about.
 * @return `POSITION`, `NORMAL`, `TANGENT`, `BITANGENT`, `COLOR`, `TEXCOORD`, `JOINTS`,
 *         `WEIGHTS` or `CUSTOM`.
 */
MH_LOTTE_API std::string_view channelSemanticName(VertexChannel channel);

/**
 * @brief The Direct3D semantic index of a channel.
 * @param channel Channel to ask about.
 * @return The set index (`TEXCOORD_3` is 3, `COLOR_1` is 1, `JOINTS_1` is 1), `0` for the
 *         unnumbered channels, and `0`-`3` for the custom streams.
 */
MH_LOTTE_API std::uint32_t channelSemanticIndex(VertexChannel channel);

/** @brief Short, stable name of a channel.
 * @param channel Channel to name.
 * @return A lower-case name (`position`, `texCoord0`, `custom2`), for diagnostics and tests.
 */
MH_LOTTE_API std::string_view channelName(VertexChannel channel);

/**
 * @brief Recovers a channel from the Direct3D semantic a descriptor carries.
 * @param semantic Semantic name, as `Kld::AttributeDescriptor::SemanticName` holds it.
 * @param index Semantic index.
 * @param channel Receives the channel on success.
 * @return True when the pair names a channel.
 *
 * This is the inverse of @ref channelSemanticName / @ref channelSemanticIndex, and it is what
 * lets a producer hand over an attribute *name* (a glTF `TEXCOORD_1`, an Assimp
 * `mTextureCoords[1]`) and receive the channel the layout speaks.
 */
MH_LOTTE_API bool channelFromSemantic(std::string_view semantic, std::uint32_t index,
									  VertexChannel& channel);


/**
 * @brief Byte size of one attribute of a primitive type.
 * @param type Portable element format.
 * @return Bytes per vertex for that attribute (`F32x3` is 12, `UN8x4` is 4, `F2x16` is 4);
 *         `0` for `Kld::PrimitiveType::INVALID`.
 */
MH_LOTTE_API std::uint32_t primitiveTypeSize(Kld::PrimitiveType type);

/**
 * @brief Owns the attribute array a `Kld::VertexDescriptor` points into.
 *
 * Kaldi's descriptor holds a `std::span`, so *something* has to own the array and outlive the
 * descriptor. This class is that owner: copyable, movable, and stable - a copy deep-copies the
 * array and re-points its own descriptor at it, which a raw `std::span` cannot do.
 */
class MH_LOTTE_API VertexLayout
{
  public:
	/** @brief Constructs an empty layout (stride `0`, no attributes). */
	VertexLayout() = default;

	/**
	 * @brief Adopts an attribute array.
	 * @param attributes Attributes in location order.
	 */
	explicit VertexLayout(std::vector<Kld::AttributeDescriptor> attributes);

	/**
	 * @brief Copy-constructs and re-points the descriptor.
	 * @param other Layout to copy.
	 */
	VertexLayout(const VertexLayout& other);

	/**
	 * @brief Copy-assigns and re-points the descriptor.
	 * @param other Layout to copy.
	 * @return This layout.
	 */
	VertexLayout& operator=(const VertexLayout& other);

	/**
	 * @brief Move-constructs and re-points the descriptor.
	 * @param other Layout to move from.
	 */
	VertexLayout(VertexLayout&& other) noexcept;

	/**
	 * @brief Move-assigns and re-points the descriptor.
	 * @param other Layout to move from.
	 * @return This layout.
	 */
	VertexLayout& operator=(VertexLayout&& other) noexcept;

	/** @brief Destroys the layout. */
	~VertexLayout() = default;

	/**
	 * @brief The descriptor to hand to Kaldi.
	 * @return A descriptor whose span points into this object.
	 */
	[[nodiscard]] const Kld::VertexDescriptor& descriptor() const noexcept
	{
		return description;
	}

	/**
	 * @brief The attributes, in location order.
	 * @return The attributes.
	 */
	[[nodiscard]] const std::vector<Kld::AttributeDescriptor>& attributes() const noexcept
	{
		return entries;
	}

	/**
	 * @brief Byte size of one vertex.
	 * @return The stride.
	 */
	[[nodiscard]] std::size_t stride() const noexcept { return description.stride; }

	/**
	 * @brief Byte size of one instance record.
	 * @return The per-instance stream stride; `0` when the layout has no instance attribute.
	 */
	[[nodiscard]] std::size_t instanceStride() const noexcept
	{
		return description.instanceStride;
	}

	/**
	 * @brief Whether the layout has any attribute.
	 * @return True when @ref attributes is not empty.
	 */
	[[nodiscard]] bool empty() const noexcept { return entries.empty(); }

  private:
	/// @brief Re-points the descriptor at @ref entries after a copy or move.
	void rebind() noexcept;

	/// @brief Attributes in location order.
	std::vector<Kld::AttributeDescriptor> entries;
	/// @brief The descriptor Kaldi sees.
	Kld::VertexDescriptor description {};
};

/**
 * @brief Collects channels and their formats, then builds the layout.
 *
 * ```cpp
 * const VertexLayout layout = VertexLayoutBuilder {}
 *     .with(VertexChannel::Position)
 *     .with(VertexChannel::Normal)
 *     .with(VertexChannel::TexCoord0, Kld::F2x16)
 *     .with(VertexChannel::Colour0)
 *     .build();
 * ```
 *
 * A channel added twice keeps its last format; a channel removed and re-added returns to its
 * canonical position. `build()` is `const` and allocates a fresh array, so one builder can
 * describe a family of layouts (a shadow pass that keeps only position, for instance) without
 * being consumed.
 */
class MH_LOTTE_API VertexLayoutBuilder
{
  public:
	/**
	 * @brief Adds a channel with its default format.
	 * @param channel Channel to add.
	 * @return This builder.
	 */
	VertexLayoutBuilder& with(VertexChannel channel);

	/**
	 * @brief Adds a channel with an explicit format.
	 * @param channel Channel to add.
	 * @param format Portable element format.
	 * @return This builder.
	 */
	VertexLayoutBuilder& with(VertexChannel channel, Kld::PrimitiveType format);

	/**
	 * @brief Adds a per-instance channel with its default format.
	 * @param channel Channel to add to the per-instance stream.
	 * @return This builder.
	 *
	 * The attribute is appended after every per-vertex channel and carries
	 * `Kld::VertexStepMode::Instance`; its offset is measured in the instance record.
	 */
	VertexLayoutBuilder& withInstance(VertexChannel channel);

	/**
	 * @brief Adds a per-instance channel with an explicit format.
	 * @param channel Channel to add to the per-instance stream.
	 * @param format Portable element format.
	 * @return This builder.
	 */
	VertexLayoutBuilder& withInstance(VertexChannel channel, Kld::PrimitiveType format);

	/**
	 * @brief Removes a channel.
	 * @param channel Channel to remove.
	 * @return This builder.
	 */
	VertexLayoutBuilder& without(VertexChannel channel);

	/**
	 * @brief Tests for a channel.
	 * @param channel Channel to test.
	 * @return True when the channel will be in the per-vertex stream.
	 */
	[[nodiscard]] bool contains(VertexChannel channel) const;

	/**
	 * @brief Tests for a per-instance channel.
	 * @param channel Channel to test.
	 * @return True when the channel will be in the per-instance stream.
	 */
	[[nodiscard]] bool containsInstance(VertexChannel channel) const;

	/**
	 * @brief The channels in the order they were added.
	 * @return Channel and format pairs.
	 */
	[[nodiscard]] const std::vector<std::pair<VertexChannel, Kld::PrimitiveType>>& entries()
		const noexcept
	{
		return channels;
	}

	/**
	 * @brief Builds the layout.
	 * @return A layout that owns its attribute array: per-vertex channels in canonical order,
	 *         then the per-instance channels in canonical order, with both strides derived.
	 */
	[[nodiscard]] VertexLayout build() const;

  private:
	/// @brief Channels in insertion order; `build()` sorts them.
	std::vector<std::pair<VertexChannel, Kld::PrimitiveType>> channels;
	/// @brief Per-instance channels in insertion order; `build()` sorts and appends them.
	std::vector<std::pair<VertexChannel, Kld::PrimitiveType>> instanceChannels;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEVERTEXFORMAT_HPP


