#ifndef EUPHCLUT_HPP
#define EUPHCLUT_HPP
/**
 * @file EuphClut.hpp
 * @brief A 3D colour lookup table, and the 2D tile atlas it is usually shipped as.
 *
 * Colour grading in this engine is a three-dimensional lookup: a shader samples a
 * `size x size x size` cube of RGB triples and gets the graded colour back, with the
 * hardware's trilinear filter doing the interpolation. That needs a **3D texture**
 * (`Kld::OpCreateTexture3D`, `Kld::TextureBindingType::Texture3D`), and this class is the
 * CPU half: it owns the voxels and can be built from either a generated table or a 2D
 * atlas image.
 *
 * @section euph_clut_atlas The 2D atlas layout
 *
 * Tools and shops ship LUTs as a flat image far more often than as a volume, because a PNG
 * is smaller and every image viewer can show it. The layout this loader accepts is the
 * "one tile per blue slice" one:
 *
 * - the cube edge is `size`; there are `size` blue slices;
 * - the image is a grid of `size x size` tiles, `tilesPerRow` across and as many rows as
 *   the height allows;
 * - tile `b` (the blue slice) sits at column `b % tilesPerRow`, row `b / tilesPerRow`;
 * - inside a tile, the pixel at `(r, g)` *offset* is the voxel at red `r`, green `g`.
 *
 * For a `64 x 64 x 64` table that is the familiar `512 x 512` image with an `8 x 8` grid of
 * tiles, filled left to right and top to bottom. The inverse mapping (atlas pixel to
 * voxel) is what `Clut::fromAtlas` implements; `Clut::tilesPerRow` is derived from the image
 * width, so a 32-cube shipped as `128 x 256` (four tiles per row, two rows) loads the same
 * way as a 64-cube shipped as `512 x 512`.
 *
 * @section euph_clut_storage Storage and interpretation
 *
 * Voxels are RGBA8, **blue-major**: index `(b * size + g) * size + r`. That is the order a
 * 3D texture upload wants (a `GL_TEXTURE_3D` upload with no pixel-unpack swizzle, and the
 * same slice layout Vulkan takes), so the upload copies the buffer and never reorders it.
 *
 * The values are *as stored in the table*: no colour-space conversion happens here. A LUT
 * built for log-encoded input must be fed log-encoded values by the shader, and one built
 * for display-referred sRGB must be fed sRGB; `Clut::sample` simply interpolates.
 *
 * @section euph_clut_reuse What this is built from
 *
 * Nothing here invents a container, a pixel format or an interpolation rule. The class is a
 * **thin** wrapper over types that already exist in this module and in Elvavena:
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | voxel storage | `std::pmr::vector<PixelRGBA_U8>` | a byte buffer with hand-written `* 4` arithmetic |
 * | byte/float conversion | `PixelRGBA_U8::fromKernel` / `toKernel` | manual `value * 255 + 0.5` |
 * | atlas storage | `Image2D<PixelRGBA_U8>` (pixels, dimensions, `getPixels`) | a pointer + width/height pair |
 * | atlas from a decode | `fromDecodeTargetToImage` (the module's own converter) | switching on `Format` by hand |
 * | trilinear sampling | `Elv::Util::TrilinearWeights<float>` | a hand-rolled lerp ladder |
 *
 * That is the point of the type. `docs/PROCEDURAL.md` §6 makes it a rule: before adding a
 * container or a conversion, find the one that exists, and name in the header why the
 * existing one was not enough if it really was not.
 *
 * @section euph_clut_why Why not a 2D approximation
 *
 * Because the alternative is a shader that reconstructs one slice from two texture fetches
 * plus a lerp - and every tool that ships a LUT already has a volume. The atlas exists to
 * make the *file* small; the GPU should still see a cube.
 */
#include <Euphemy/Config/EuphLib.hpp>
#include <Euphemy/Media/Image/EuphImage.hpp>
#include <cstdint>
#include <memory_resource>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace Euph {
namespace Media {
namespace Image {

/**
 * @brief A 3D colour lookup table (CLUT) as a blue-major RGBA8 cube.
 *
 * Default-constructed instances are empty and report `valid() == false`; build one with
 * @ref identity or @ref fromAtlas. Copyable, and cheap to move.
 */
class MH_EUPH_API Clut {
public:
	/** @brief Constructs an empty table. */
	Clut();

	/**
	 * @brief Constructs an empty table with a custom memory resource.
	 * @param memResource Resource used for the voxel buffer.
	 */
	explicit Clut(std::pmr::memory_resource* memResource);

	/**
	 * @brief Builds the identity table ("no grading") of a given edge length.
	 * @param size Cube edge; `0` produces an empty table.
	 * @return A table whose voxel `(r, g, b)` holds `(r, g, b) / (size - 1)`.
	 *
	 * Useful as a default so a grading pass can stay enabled while no LUT is loaded.
	 */
	[[nodiscard]] static Clut identity(unsigned size);

	/**
	 * @brief Builds a table from a 2D tile atlas.
	 * @param atlas Atlas image; its pixels are the tiles, packed RGBA8.
	 * @param size Cube edge the atlas encodes; at least 2.
	 * @param error Optional out-parameter receiving a human-readable reason on failure.
	 * @return The table, or an empty one when the atlas geometry does not describe a cube.
	 *
	 * The width must be a whole number of `size`-wide tiles, the height a whole number of
	 * `size`-tall rows, and the grid must contain at least `size` tiles (one per blue
	 * slice). Anything else is rejected rather than guessed at.
	 */
	[[nodiscard]] static Clut fromAtlas(const Image2D<PixelRGBA_U8>& atlas, unsigned size,
										std::string* error = nullptr);

	/**
	 * @brief Builds a table from a decoded image's first frame.
	 * @param source Decoded image; must convert to `RGBA8U` and hold at least one frame.
	 * @param size Cube edge the atlas encodes; at least 2.
	 * @param error Optional out-parameter receiving a human-readable reason on failure.
	 * @return The table, or an empty one when the format or the geometry is wrong.
	 *
	 * The conversion is the module's own `fromDecodeTargetToImage`, so a format that cannot
	 * become `RGBA8U` is rejected by the same code every other image path uses - a LUT that
	 * was silently re-encoded would be worse than one that failed to load.
	 */
	[[nodiscard]] static Clut fromAtlas(const DecodeTarget& source, unsigned size,
										std::string* error = nullptr);

	/** @brief True when the table has a cube of voxels. */
	[[nodiscard]] bool valid() const noexcept { return size_ > 0; }
	/** @brief Cube edge in voxels (`0` for an empty table). */
	[[nodiscard]] unsigned size() const noexcept { return size_; }
	/** @brief Tiles across the atlas this table was read from (`0` for a generated one). */
	[[nodiscard]] unsigned tilesPerRow() const noexcept { return tilesPerRow_; }

	/**
	 * @brief The voxel buffer, `size()^3` entries, blue-major.
	 * @return Read-only view of the cube; empty for an invalid table.
	 *
	 * This is exactly what the 3D-texture upload takes (`voxels().data()`, with
	 * `format()` and `size()` for the rest of the description): no reordering, no copy
	 * beyond the one the command payload needs.
	 */
	[[nodiscard]] std::span<const PixelRGBA_U8> voxels() const noexcept;

	/** @brief The pixel format of the voxel buffer (`RGBA8U`). */
	[[nodiscard]] Format format() const noexcept { return PixelRGBA_U8::FMT_ID; }

	/**
	 * @brief Trilinearly samples the cube.
	 * @param coordinate Position in `[0, 1]` per axis; clamped at the edges.
	 * @return The graded colour in the module's colour kernel (linear `[0, 1]` channels).
	 *
	 * This is the CPU reference the grading shader is checked against: same coordinates,
	 * same clamp-to-edge rule, and the same `Elv::Util::TrilinearWeights` the image sampler
	 * uses for its bilinear case - so a mismatch is a bug in one of the two rather than a
	 * rounding difference.
	 */
	[[nodiscard]] glm::fvec4 sample(const glm::fvec3& coordinate) const noexcept;

	/**
	 * @brief Reads one voxel exactly, without interpolation.
	 * @param r Red index in `[0, size())`.
	 * @param g Green index in `[0, size())`.
	 * @param b Blue index in `[0, size())`.
	 * @return The stored pixel; a default-constructed one when the table is invalid or an
	 *         index is out of range.
	 */
	[[nodiscard]] PixelRGBA_U8 voxel(unsigned r, unsigned g, unsigned b) const;

	/**
	 * @brief Writes the cube back out as a 2D tile atlas.
	 * @param width Receives the atlas width; zero for an empty table.
	 * @param height Receives the atlas height; zero for an empty table.
	 * @return The atlas image, or an empty one for an empty table.
	 *
	 * The inverse of @ref fromAtlas with the same tile order; it exists so a table can be
	 * round-tripped (which is how the loader's geometry is tested) and so tooling can dump a
	 * loaded LUT for inspection.
	 */
	[[nodiscard]] Image2D<PixelRGBA_U8> toAtlas(unsigned& width, unsigned& height) const;

private:
	unsigned size_ = 0;        ///< Cube edge in voxels.
	unsigned tilesPerRow_ = 0; ///< Atlas tiles across, when the table came from one.
	std::pmr::vector<PixelRGBA_U8> voxels_; ///< `size_^3` pixels, blue-major.
};

} // namespace Image
} // namespace Media
} // namespace Euph

#endif // EUPHCLUT_HPP
