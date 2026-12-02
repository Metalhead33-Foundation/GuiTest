#ifndef EUPHPKM_HPP
#define EUPHPKM_HPP
/**
 * @file EuphPKM.hpp
 * @brief Reader for PKM containers (ETC1/ETC2/EAC payloads with a short header).
 *
 * Ericsson's PKM is what ETC looks like when it travels: a 12-byte header naming a codec and an
 * extent, then the blocks. Version 1 (`PKM 10`) is single-level ETC1 from an OpenGL ES 2.0
 * pipeline; version 2 (`PKM 20`) adds a per-level width/height table, which is the only way to
 * carry a mip chain through the format.
 *
 * ```text
 *   0  "PKM "          4 bytes, magic
 *   4  "10" or "20"    2 bytes, version (ASCII)
 *   6  format          2 bytes, big-endian codec id
 *   8  width           2 bytes, big-endian, base level
 *  10  height          2 bytes, big-endian, base level
 *  12  (v2 only) per-mip: width 2, height 2, then that level's blocks
 * ```
 *
 * The fixed part is **twelve** bytes. Treating it as sixteen - a natural mistake, since the
 * level table starts with two 16-bit extents - makes every version 2 file look as though its
 * first level is a pair of zeros.
 *
 * Every field inside the file is big-endian, which is the detail a reader written against a
 * little-endian host gets wrong first.
 */
#include <Euphemy/Media/Image/EuphImageDecodeTarget.hpp>
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <Euphemy/Config/EuphLib.hpp>
#include <cstddef>

namespace Euph {
namespace Media {
namespace Image {
namespace PKM {

/**
 * @struct ImageInfo
 * @brief The PKM header, resolved into Euphemy terms.
 */
struct MH_EUPH_API ImageInfo {
	Format format = Format::INVALID; ///< Resolved block format.
	unsigned width = 0;				 ///< Base level width in texels.
	unsigned height = 0;			 ///< Base level height in texels.
	unsigned mipCount = 1;			 ///< Levels present in the file.
	bool version2 = false;			 ///< True for the `PKM 20` header with per-mip extents.
	std::size_t dataOffset = 12;	 ///< Offset of the first block or level-table entry.
};

/**
 * @brief Reads and validates the PKM header.
 * @param iodev Device to read from.
 * @return The resolved layout.
 * @throws std::runtime_error On a bad magic, an unknown version, a codec id this reader does not
 *         know, or a zero extent.
 */
MH_EUPH_API ImageInfo inspect(Elv::Io::Device& iodev);

/**
 * @brief Decodes a PKM file into a decode target.
 * @param iodev Device to read from.
 * @param destination Target that receives one frame per mip level.
 * @throws std::runtime_error When the file is truncated or the header is invalid.
 */
MH_EUPH_API void decode(Elv::Io::Device& iodev, DecodeTarget& destination);

/**
 * @brief Maps a PKM codec id to a Euphemy format.
 * @param codec The big-endian id from the header.
 * @return The matching format, or `Format::INVALID` when the id is unknown.
 *
 * Ids 0-5 are the documented set. 6 and 7 are the sRGB spellings that some encoders emit for
 * ETC2 RGB and ETC2 RGBA; they are accepted because refusing them would refuse a file whose
 * blocks we can already read.
 */
MH_EUPH_API Format formatFromCodec(unsigned codec) noexcept;

}
}
}
}
#endif // EUPHPKM_HPP
