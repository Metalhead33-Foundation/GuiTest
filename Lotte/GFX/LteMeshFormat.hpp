#ifndef LTEMESHFILE_HPP
#define LTEMESHFILE_HPP
/**
 * @file LteMeshFormat.hpp
 * @brief The `.lmesh` binary: a channel-described mesh in one deterministic little-endian-
 *        agnostic blob, readable and writable through any @ref Elv::Io::Device.
 *
 * The format exists because @ref Lotte::Gfx::VertexLayout made it possible: a mesh can now
 * describe itself, so a file only has to store that description plus the bytes.
 *
 * ```text
 * u32  magic     'LMSH' (0x4C4D5348)
 * u16  version   1
 * u16  flags     must be 0 (reserved)
 * str  name      length-prefixed, as Elv::Io::DataStream writes strings
 * u32  stride
 * u32  vertexCount
 * u8   channelCount
 * rep  channelCount times: u8 channel, u16 format
 * raw  vertexCount * stride bytes of interleaved vertices
 * u32  indexCount
 * raw  indexCount * u32, big endian
 * u32  submeshCount
 * rep  submeshCount times: u32 material, u32 indexOffset, u32 indexCount, i32 vertexOffset
 * ```
 *
 * Every scalar goes through @ref Elv::Io::DataStream with its default big-endian conversion,
 * so the file is byte-identical on every host; the two raw payloads carry their own
 * endianness explicitly (the vertex blob is already in the layout's formats, the index blob is
 * emitted big-endian word by word).
 *
 * @section lte_mesh_file_compression Compression and encryption are *device* layers
 *
 * The format has no compression flag, and that is deliberate: Euphemy already ships device
 * proxies for both concerns, so the composition is the answer rather than a field.
 *
 * | Want | Wrap the device in |
 * |---|---|
 * | smaller files | `Euphemy::Io::ZstdCompressor` / `ZstdDecompressor`, or the Snappy pair |
 * | encrypted files | `Euphemy::Io::CryptoProxyDevice` |
 *
 * A `.lmesh.zst` is therefore written exactly as a `.lmesh` - through a compressor - and read
 * back through the decompressor, with no format switch and no magic-number guessing. The one
 * requirement is that the reader knows which proxy to install, which is a file-name/extension
 * decision, not a file-content one. The `[mesh]` tests round-trip through both the plain
 * memory device and the zstd pair.
 *
 * @section lte_mesh_file_quantisation Quantisation
 *
 * No quantisation stage: a channel's *format* is the quantisation. A caller that wants
 * 8-bit normals writes `UN8x4` colours and `F2x16` UVs when it builds the layout, and the
 * bytes in the file are already small. `Elv::Util::FixedPoint` is available for the day a
 * fixed-point channel becomes a Kaldi `PrimitiveType`, and `writeAttribute` is the single
 * place that would learn it.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteMeshData.hpp>
#include <Lotte/GFX/LteBezier.hpp>
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <cstdint>
#include <optional>
#include <string>

namespace Lotte {
namespace Gfx {

/** @brief Magic number of a `.lmesh` file: the bytes `LMSH`. */
inline constexpr std::uint32_t MeshFileMagic = 0x4C4D5348u;

/** @brief Version this build writes and the only one it reads. */
inline constexpr std::uint16_t MeshFileVersion = 1;

/** @brief Largest vertex or index payload the reader accepts, in bytes. */
inline constexpr std::size_t MeshFilePayloadLimit = 512u * 1024u * 1024u;

/** @brief How a read or a write ended. */
enum class MeshFileStatus : std::uint8_t {
	Ok,          ///< The operation completed.
	DeviceError, ///< The device refused a read or a write.
	BadMagic,    ///< The stream does not start with @ref MeshFileMagic.
	BadVersion,  ///< The version is not @ref MeshFileVersion.
	BadLayout,   ///< A channel or a format is not one this build knows, or the stride disagrees.
	Truncated    ///< The stream ended before the mesh did, or a size was implausible.
};

/** @brief The result of one read. */
struct MeshReadResult {
	/// @brief What happened.
	MeshFileStatus status = MeshFileStatus::Ok;
	/// @brief Human-readable detail; empty when @ref status is @ref MeshFileStatus::Ok.
	std::string message;
	/// @brief The mesh; engaged only when @ref status is @ref MeshFileStatus::Ok.
	std::optional<MeshData> mesh;

	/// @brief True when the read succeeded.
	[[nodiscard]] bool ok() const noexcept { return status == MeshFileStatus::Ok; }
};

/** @brief The result of one write. */
struct MeshWriteResult {
	/// @brief What happened.
	MeshFileStatus status = MeshFileStatus::Ok;
	/// @brief Human-readable detail; empty when @ref status is @ref MeshFileStatus::Ok.
	std::string message;

	/// @brief True when the write succeeded.
	[[nodiscard]] bool ok() const noexcept { return status == MeshFileStatus::Ok; }
};

/**
 * @brief Writes one mesh.
 * @param device Device to write to; the caller opens and closes it.
 * @param mesh Mesh to write.
 * @return The result.
 */
MH_LOTTE_API MeshWriteResult writeMesh(Elv::Io::Device& device, const MeshData& mesh);

/**
 * @brief Reads one mesh.
 * @param device Device to read from.
 * @return The result, with the mesh when it succeeded.
 */
MH_LOTTE_API MeshReadResult readMesh(Elv::Io::Device& device);

/** @brief Magic of a Bézier patch topology file: the bytes `LBP1`. */
inline constexpr std::uint32_t BezierPatchFileMagic = 0x4C425031u;
/** @brief Version this build writes and the only one it reads. */
inline constexpr std::uint16_t BezierPatchFileVersion = 1;

/** @brief The result of one @ref readBezierTopology call. */
struct BezierTopologyReadResult {
MeshFileStatus status = MeshFileStatus::Ok; ///< What happened.
std::string message;                        ///< Detail; empty on success.
std::optional<BezierTopology> topology;     ///< The topology when successful.
/// @brief True when the read succeeded.
[[nodiscard]] bool ok() const noexcept { return status == MeshFileStatus::Ok; }
};

/**
 * @brief Writes one Bézier patch topology (`.lmesh`-family patch producer).
 * @param device Device to write to; the caller opens and closes it.
 * @param topology Lattice to write; must satisfy @ref BezierTopology::isValid.
 * @return The result.
 */
MH_LOTTE_API MeshWriteResult writeBezierTopology(Elv::Io::Device& device,
const BezierTopology& topology);

/**
 * @brief Reads one Bézier patch topology.
 * @param device Device to read from.
 * @return The result, with the topology when it succeeded.
 */
MH_LOTTE_API BezierTopologyReadResult readBezierTopology(Elv::Io::Device& device);

} // namespace Gfx
} // namespace Lotte

#endif // LTEMESHFILE_HPP
