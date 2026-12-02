#ifndef EUPHASTC_HPP
#define EUPHASTC_HPP
/**
 * @file EuphASTC.hpp
 * @brief Reader for the stand-alone `.astc` container.
 *
 * The container is minimal to the point of being self-describing, which is the point: 16 bytes
 * of header, then blocks.
 *
 * ```text
 *   0  magic        4 bytes, 0x5CA1AB13 little-endian (reads as 13 AB A1 5C)
 *   4  blockWidth   1 byte, 4..12
 *   5  blockHeight  1 byte, 4..12
 *   6  blockDepth   1 byte, 1 for a 2D image
 *   7  width        3 bytes, little-endian
 *  10  height       3 bytes, little-endian
 *  13  depth        3 bytes, little-endian (1 for a 2D image)
 *  16  blocks       16 bytes per block, exactly ceil(w/bw) * ceil(h/bh)
 * ```
 *
 * Two consequences of the header shape matter to a reader:
 *
 * - the **block footprint is the format**. ASTC has one bitstream and fourteen legal 2D
 *   footprints, so "which format" is answered by the header rather than by a codec id;
 * - the extents are **24-bit**, so the size check cannot be a 16-bit one, and the depth field is
 *   present even for 2D files.
 *
 * The container has no field for sRGB: an ASTC block stream is either, and the choice is made at
 * compression time. The reader therefore takes it as a parameter rather than guessing.
 */
#include <Euphemy/Media/Image/EuphImageDecodeTarget.hpp>
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <Euphemy/Config/EuphLib.hpp>
#include <cstddef>

namespace Euph {
namespace Media {
namespace Image {
namespace ASTC {

/**
 * @struct ImageInfo
 * @brief The `.astc` header, resolved into Euphemy terms.
 */
struct MH_EUPH_API ImageInfo {
	Format format = Format::INVALID; ///< Block format implied by the footprint.
	unsigned blockWidth = 0;		 ///< Block width in texels.
	unsigned blockHeight = 0;		 ///< Block height in texels.
	unsigned width = 0;				 ///< Image width in texels.
	unsigned height = 0;			 ///< Image height in texels.
	std::size_t dataOffset = 16;	 ///< Offset of the first block.
};

/**
 * @brief Reads and validates the `.astc` header.
 * @param iodev Device to read from.
 * @return The resolved layout.
 * @throws std::runtime_error On a bad magic, a 3D image, an illegal footprint or a zero extent.
 */
MH_EUPH_API ImageInfo inspect(Elv::Io::Device& iodev);

/**
 * @brief Decodes a `.astc` file into a decode target.
 * @param iodev Device to read from.
 * @param destination Target that receives exactly one frame.
 * @param srgb Interprets the block stream as sRGB; the file does not record the choice.
 * @throws std::runtime_error When the file is truncated or the header is invalid.
 */
MH_EUPH_API void decode(Elv::Io::Device& iodev, DecodeTarget& destination, bool srgb = false);

/**
 * @brief Maps a block footprint to a Euphemy format.
 * @param width Block width in texels.
 * @param height Block height in texels.
 * @param srgb Selects the sRGB variant of the footprint.
 * @return The format, or `Format::INVALID` when the footprint is not one ASTC allows.
 */
MH_EUPH_API Format formatFromFootprint(unsigned width, unsigned height, bool srgb) noexcept;

}
}
}
}
#endif // EUPHASTC_HPP
