#ifndef EUPHDDS_HPP
#define EUPHDDS_HPP
/**
 * @file EuphDDS.hpp
 * @brief DirectDraw Surface (DDS) container reading, including its Direct3D 10/11 extension.
 *
 * A DDS file is a 128-byte legacy header, an optional 20-byte Direct3D 10 header that replaces
 * the legacy pixel-format field, and then the surfaces. Two things about that shape drive this
 * reader:
 *
 * - the **legacy header can only name four block formats** (DXT1/3/5 through a FourCC, BC4/BC5
 *   through vendor FourCCs), so BC6H, BC7 and the sRGB variants exist only in the DX10 header;
 * - the DX10 header introduces **arrays** (`arraySize`) and a **resource dimension**, which is
 *   what separates a cubemap from six unrelated slices.
 *
 * The reader therefore resolves a format from either source, derives how many surfaces follow
 * from the headers rather than from the file length, and reports the whole layout through
 * `inspect()` before `decode()` copies a byte. Decoding is deliberately *not* a decompression
 * step: the block data is handed to the caller unchanged, because a GPU that supports the format
 * should never be made to look at RGBA8 in between.
 *
 * @section euphpdds_layout Frame ordering
 *
 * `DecodeTarget` stores a flat frame list, so the reader fixes an order and documents it:
 *
 * ```text
 * frame index = ((slice * faceCount + face) * mipCount + mip)          + volume depth offsets
 * ```
 *
 * For a volume texture the mip's depth slices become consecutive frames instead of array
 * slices, and `slice`/`face` are always 0. `ImageInfo::surfaceCount()` returns the number the
 * reader will emit, which is what a consumer should compare against.
 */
#include <Euphemy/Media/Image/EuphImageDecodeTarget.hpp>
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <Euphemy/Config/EuphLib.hpp>
#include <cstddef>

namespace Euph {
namespace Media {
namespace Image {
namespace DDS {

/**
 * @struct ImageInfo
 * @brief Everything the DDS headers say about the surfaces that follow them.
 *
 * Produced by @ref inspect, which reads headers only. It exists so a loader can decide whether it
 * can handle a file - a device without BC6H support, a renderer that rejects volumes - without
 * paying for the pixel data first.
 */
struct MH_EUPH_API ImageInfo {
	Format format = Format::INVALID; ///< Resolved Euphemy format; `INVALID` before `inspect`.
	unsigned width = 0;				 ///< Base level width in texels.
	unsigned height = 0;			 ///< Base level height in texels.
	unsigned depth = 1;				 ///< Depth for volume textures, 1 otherwise.
	unsigned mipCount = 1;			 ///< Mip levels present in the file (never 0).
	unsigned arraySize = 1;			 ///< Array slices from the DX10 header, 1 when absent.
	unsigned faceCount = 1;			 ///< 6 for a cubemap, 1 otherwise.
	bool cubemap = false;			 ///< True when the legacy or DX10 header marks a cubemap.
	bool volume = false;			 ///< True when the resource is a 3D texture.
	unsigned dxgiFormat = 0;		 ///< Raw DXGI format id, 0 when there is no DX10 header.
	bool hasDx10Header = false;		 ///< True when the 20-byte DX10 header was present.
	std::size_t dataOffset = 0;		 ///< File offset of the first surface.

	/**
	 * @brief Number of frames @ref decode will emit for this file.
	 * @return Array slices times faces times mip levels, with volume depth slices expanded.
	 */
	[[nodiscard]] std::size_t surfaceCount() const noexcept;
};

/**
 * @brief Reads and validates the DDS headers without touching the payload.
 * @param iodev Device to read from; its position is not preserved.
 * @return The resolved layout.
 * @throws std::runtime_error When the magic, a header size, an extent or the format is invalid,
 *         or when the device is too short to hold the declared surfaces.
 *
 * The size check happens here rather than in @ref decode so that a corrupt file is rejected
 * before anything allocates.
 */
MH_EUPH_API ImageInfo inspect(Elv::Io::Device& iodev);

/**
 * @brief Decodes a DDS image, keeping the block-compressed payload as it was stored.
 * @param iodev The IO device to read the DDS image from.
 * @param destination Decode target, where the frames will be stored.
 *
 * The target's format is set to the file's, so a BC7 file yields `Format::B_BC7U` and frames
 * whose bytes are BC7 blocks. Frames are emitted in the order documented at the top of this
 * header; `inspect(iodev).surfaceCount()` is the expected count.
 */
void MH_EUPH_API decode(Elv::Io::Device& iodev, DecodeTarget& destination);

/**
 * @brief Maps a DXGI format id to a Euphemy format.
 * @param dxgiFormat The `DXGI_FORMAT` value from a DDS DX10 header.
 * @return The matching format, or `Format::INVALID` when this reader cannot represent it.
 *
 * Exposed because it is the piece a tool (a DDS inspector, a recompressor) wants on its own; the
 * decoder is one caller, not the only possible one.
 */
MH_EUPH_API Format formatFromDxgi(unsigned dxgiFormat) noexcept;

}
}
}
}
#endif // EUPHDDS_HPP
