#ifndef EUPHKTX2_HPP
#define EUPHKTX2_HPP
/**
 * @file EuphKTX2.hpp
 * @brief Reader for the KTX 2.0 container: header, level index, DFD/KVD and supercompressed levels.
 *
 * KTX 2.0 is a container rather than one compression format: a 12-byte identifier, an 80-byte
 * little-endian header, a per-mip level index, the Data Format Descriptor (DFD), optional
 * Key/Value Data (KVD), optional Supercompression Global Data (SGD) and the mip images. This
 * reader resolves the container into the existing `Format` table and fills a `DecodeTarget` the
 * same way the DDS, PKM and `.astc` readers do.
 *
 * @section euph_ktx2_scope What is supported, and what is refused by name
 *
 * Supported: schemes `0` (none), `2` (Zstandard through `Euph::Io::ZstdDecompressor`) and `3`
 * (ZLIB) for levels carrying a direct GPU format or an uncompressed layout; 1D/2D images, mip
 * chains, arrays, cubemaps and uncompressed volumes; DFD validation; `KTXorientation`/`KTXswizzle`
 * validation.
 *
 * Refused rather than guessed at: scheme `1` (BasisLZ) and `vkFormat == 0` with an `ETC1S`/`UASTC`
 * DFD model (they need a Basis Universal transcoder), 3D block-compressed formats, orientation
 * other than `rd`, swizzle other than identity (`rgba` or absent), unknown `vkFormat` ids,
 * malformed DFD/KVD/SGD tables and truncated levels.
 *
 * @section euph_ktx2_layout Frame ordering
 *
 * For 2D images, arrays and cubemaps the reader emits frames in the DDS order:
 * `frame = ((slice * faceCount + face) * mipCount + mip)`. Uncompressed volumes are mip-major,
 * then z, with `slice`/`face` zero. `ImageInfo::surfaceCount()` returns the expected count.
 *
 * @section euph_ktx2_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | decoded frame storage and format | `DecodeTarget`, `Frame`, `Format` | a second image/frame type |
 * | little-endian field parsing | `Elv::Io::DataStream<Elv::Util::Endian::Little>` | byte-cursor helpers |
 * | block extent and level size | `blockCompressionLayout`, `compressedLevelByteSize`, `isBlockCompressed`, `pixelByteSize` | a second block table |
 * | Zstandard decompression | `Euph::Io::ZstdDecompressor`, `ReadOnlyBufferWrapper` | a second Zstd wrapper |
 * | ZLIB decompression | system zlib (`-lz`) through `uncompress` | a second Deflate implementation |
 */
#include <Euphemy/Media/Image/EuphImageDecodeTarget.hpp>
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <Euphemy/Config/EuphLib.hpp>
#include <cstddef>
#include <cstdint>

namespace Euph {
namespace Media {
namespace Image {
namespace KTX2 {

/**
 * @struct ImageInfo
 * @brief The KTX 2.0 header and DFD, resolved into Euphemy terms.
 */
struct MH_EUPH_API ImageInfo {
	Format format = Format::INVALID;          ///< Resolved Euphemy format; `INVALID` before `inspect`.
	unsigned width = 0;                       ///< Base level width in texels.
	unsigned height = 0;                      ///< Base level height in texels (1 for a 1D image).
	unsigned depth = 1;                       ///< Base level depth (1 unless a volume).
	unsigned mipCount = 1;                    ///< Mip levels present in the file (never 0).
	unsigned arraySize = 1;                   ///< Array layers; `layerCount == 0` resolves to 1.
	unsigned faceCount = 1;                   ///< 6 for a cubemap, 1 otherwise.
	bool cubemap = false;                     ///< True when `faceCount == 6`.
	bool volume = false;                      ///< True when `pixelDepth > 1`.
	std::uint32_t vkFormat = 0;               ///< Raw Vulkan format id from the header.
	std::uint32_t supercompressionScheme = 0; ///< 0 none, 2 Zstandard, 3 ZLIB.
	std::uint32_t typeSize = 1;               ///< Header `typeSize`, validated against the format.
	std::size_t levelIndexOffset = 80;        ///< File offset of the level index (always 80).
	std::size_t dfdByteOffset = 0;            ///< File offset of the Data Format Descriptor.
	std::size_t dfdByteLength = 0;            ///< Byte length of the DFD.
	std::size_t kvdByteOffset = 0;            ///< File offset of the Key/Value Data.
	std::size_t kvdByteLength = 0;            ///< Byte length of the Key/Value Data.

	/**
	 * @brief Number of frames @ref decode will emit for this file.
	 * @return Array slices times faces times mip levels, with volume depth slices expanded.
	 */
	[[nodiscard]] std::size_t surfaceCount() const noexcept;
};

/**
 * @brief Reads and validates the KTX 2.0 header, level index, DFD and KVD without reading payloads.
 * @param iodev Device to read from; its position is not preserved.
 * @return The resolved layout.
 * @throws std::runtime_error On a bad identifier, an unsupported scheme, a Basis Universal DFD,
 *         an unknown `vkFormat`, a malformed DFD/KVD, or a truncated file.
 */
MH_EUPH_API ImageInfo inspect(Elv::Io::Device& iodev);

/**
 * @brief Decodes a KTX 2.0 file into a decode target.
 * @param iodev Device to read from.
 * @param destination Target that receives one frame per surface/mip (volumes: per mip/z slice).
 * @throws std::runtime_error When the container is invalid, the scheme is unsupported, or a level
 *         fails to decompress to its declared uncompressed length.
 */
MH_EUPH_API void decode(Elv::Io::Device& iodev, DecodeTarget& destination);

/**
 * @brief Maps a Vulkan `VkFormat` id to a Euphemy format.
 * @param vkFormat The `vkFormat` value from the KTX 2.0 header.
 * @return The matching format, or `Format::INVALID` when this reader cannot represent it.
 */
MH_EUPH_API Format formatFromVkFormat(unsigned vkFormat) noexcept;

}
}
}
}
#endif // EUPHKTX2_HPP
