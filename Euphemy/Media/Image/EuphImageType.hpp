#ifndef EUPHIMAGETYPE_H
#define EUPHIMAGETYPE_H
/**
 * @file EuphImageType.hpp
 * @brief Declares the EuphImageType API in the Euphemy/Media/Image module.
 *
 * This header is part of the public declaration surface for Euphemy/Media/Image.
 * It exposes types, functions, constants, and helpers used by clients
 * and backend implementations that include this module.
 */
#include <cstdint>
#include <concepts>
#include <glm/glm.hpp>
namespace Euph {
namespace Media {
namespace Image {

/**
 * @brief Enum class representing various pixel formats.
 */
enum class Format : uint8_t {
	INVALID = 0x0000,						 ///< Invalid format.
	STANDARD_TYPE_MASK = 0x007F,				///< Mask for standard types.
	SPECIAL_TYPE_START = 0x0080,				///< Start value for special types.

	/// Standard type bases
	COLOR_COMPONENT_MASK = 0x0007,			  ///< Mask for color components.
	COLOR_RESOLUTION_MASK = 0x0078,			 ///< Mask for color resolution.
	ST_GREYSCALE = 0x0001,					///< Standard type for greyscale.
	ST_RG = 0x0002,						   ///< Standard type for two-color.
	ST_RGB = 0x0003,						  ///< Standard type for RGB.
	ST_BGR = 0x0004,						  ///< Standard type for BGR.
	ST_RGBA = 0x0005,						 ///< Standard type for RGBA.
	ST_BGRA = 0x0006,						 ///< Standard type for BGRA.
	ST_ARGB = 0x0007,						 ///< Standard type for ARGB.
	SC_UINT8 = 0x0008,						///< Standard component for 8-bit unsigned integer.
	SC_INT8 = 0x0010,						 ///< Standard component for 8-bit signed integer.
	SC_UINT16 = 0x0018,					   ///< Standard component for 16-bit unsigned integer.
	SC_INT16 = 0x0020,						///< Standard component for 16-bit signed integer.
	SC_UINT32 = 0x0028,					   ///< Standard component for 32-bit unsigned integer.
	SC_INT32 = 0x0030,						///< Standard component for 32-bit signed integer.
	SC_F16 = 0x0038,						  ///< Standard component for 16-bit floating-point.
	SC_F32 = 0x0040,						  ///< Standard component for 32-bit floating-point.
	SC_F64 = 0x0048,						  ///< Standard component for 64-bit floating-point.
	B_DXT1 = 0x50,							///< DXT1 block compression.
	B_DXT3 = 0x58,							///< DXT3 block compression.
	B_DXT5 = 0x60,							///< DXT5 block compression.

	/// S3TC and BCn are the same formats under two naming conventions. BC1/BC2/BC3 *are*
	/// DXT1/DXT3/DXT5, so they alias the historical ids rather than duplicating them; BC4
	/// onwards are new ids below. Code that speaks "BCn" never has to translate.
	B_BC1 = B_DXT1,							///< Alias of DXT1 (RGB, or 1-bit alpha).
	B_BC2 = B_DXT3,							///< Alias of DXT3 (explicit 4-bit alpha).
	B_BC3 = B_DXT5,							///< Alias of DXT5 (interpolated alpha).

	/// Start value for the block-compressed formats added after S3TC. It sits above
	/// `SPECIAL_TYPE_START`, so every existing test for "is this a standard format" (bit 0x80)
	/// keeps answering no.
	BLOCK_TYPE_START = 0x0090,
	// BT.709-era BPTC: BC4 (one channel), BC5 (two), BC6H (HDR, no alpha), BC7 (LDR RGBA).
	B_BC4U = BLOCK_TYPE_START + 0x00,		///< BC4 UNORM, single red channel.
	B_BC4S = BLOCK_TYPE_START + 0x01,		///< BC4 SNORM, single signed red channel.
	B_BC5U = BLOCK_TYPE_START + 0x02,		///< BC5 UNORM, two channels (normal maps).
	B_BC5S = BLOCK_TYPE_START + 0x03,		///< BC5 SNORM, two signed channels.
	B_BC6H_U = BLOCK_TYPE_START + 0x04,		///< BC6H unsigned half-float, HDR RGB.
	B_BC6H_S = BLOCK_TYPE_START + 0x05,		///< BC6H signed half-float, HDR RGB.
	B_BC7U = BLOCK_TYPE_START + 0x06,		///< BC7 UNORM, LDR RGB(A).
	B_BC7S = BLOCK_TYPE_START + 0x07,		///< BC7 sRGB, LDR RGB(A).
	// Ericsson Texture Compression. ETC2 and EAC are mandatory in OpenGL ES 3.0 and desktop
	// GL 4.3, which is why they are here before ASTC.
	B_ETC1_RGB8 = BLOCK_TYPE_START + 0x08,	///< ETC1 RGB, no alpha (OpenGL ES 2.0 era).
	B_ETC2_RGB8 = BLOCK_TYPE_START + 0x09,	///< ETC2 RGB, no alpha.
	B_ETC2_SRGB8 = BLOCK_TYPE_START + 0x0A, ///< ETC2 RGB, sRGB.
	B_ETC2_RGB8A1 = BLOCK_TYPE_START + 0x0B,///< ETC2 RGB with 1-bit punch-through alpha.
	B_ETC2_SRGB8A1 = BLOCK_TYPE_START + 0x0C,///< ETC2 RGB with 1-bit alpha, sRGB.
	B_ETC2_RGBA8 = BLOCK_TYPE_START + 0x0D, ///< ETC2 RGBA with 8-bit alpha.
	B_ETC2_SRGB8A8 = BLOCK_TYPE_START + 0x0E,///< ETC2 RGBA, sRGB.
	B_EAC_R11U = BLOCK_TYPE_START + 0x0F,	///< EAC single channel, unsigned.
	B_EAC_R11S = BLOCK_TYPE_START + 0x10,	///< EAC single channel, signed.
	B_EAC_RG11U = BLOCK_TYPE_START + 0x11,	///< EAC two channel, unsigned.
	B_EAC_RG11S = BLOCK_TYPE_START + 0x12,	///< EAC two channel, signed.
	// Adaptive Scalable Texture Compression, 2D LDR: the fourteen legal block footprints.
	// Every ASTC block is 16 bytes no matter its footprint; the footprint *is* the format.
	B_ASTC_4x4 = BLOCK_TYPE_START + 0x13,	///< ASTC 4x4 LDR (8 bpp).
	B_ASTC_5x4 = BLOCK_TYPE_START + 0x14,	///< ASTC 5x4 LDR.
	B_ASTC_5x5 = BLOCK_TYPE_START + 0x15,	///< ASTC 5x5 LDR.
	B_ASTC_6x5 = BLOCK_TYPE_START + 0x16,	///< ASTC 6x5 LDR.
	B_ASTC_6x6 = BLOCK_TYPE_START + 0x17,	///< ASTC 6x6 LDR.
	B_ASTC_8x5 = BLOCK_TYPE_START + 0x18,	///< ASTC 8x5 LDR.
	B_ASTC_8x6 = BLOCK_TYPE_START + 0x19,	///< ASTC 8x6 LDR.
	B_ASTC_8x8 = BLOCK_TYPE_START + 0x1A,	///< ASTC 8x8 LDR (2 bpp).
	B_ASTC_10x5 = BLOCK_TYPE_START + 0x1B,	///< ASTC 10x5 LDR.
	B_ASTC_10x6 = BLOCK_TYPE_START + 0x1C,	///< ASTC 10x6 LDR.
	B_ASTC_10x8 = BLOCK_TYPE_START + 0x1D,	///< ASTC 10x8 LDR.
	B_ASTC_10x10 = BLOCK_TYPE_START + 0x1E, ///< ASTC 10x10 LDR.
	B_ASTC_12x10 = BLOCK_TYPE_START + 0x1F, ///< ASTC 12x10 LDR.
	B_ASTC_12x12 = BLOCK_TYPE_START + 0x20, ///< ASTC 12x12 LDR.
	B_ASTC_SRGB_4x4 = BLOCK_TYPE_START + 0x21,	 ///< ASTC 4x4, sRGB.
	B_ASTC_SRGB_5x4 = BLOCK_TYPE_START + 0x22,	 ///< ASTC 5x4, sRGB.
	B_ASTC_SRGB_5x5 = BLOCK_TYPE_START + 0x23,	 ///< ASTC 5x5, sRGB.
	B_ASTC_SRGB_6x5 = BLOCK_TYPE_START + 0x24,	 ///< ASTC 6x5, sRGB.
	B_ASTC_SRGB_6x6 = BLOCK_TYPE_START + 0x25,	 ///< ASTC 6x6, sRGB.
	B_ASTC_SRGB_8x5 = BLOCK_TYPE_START + 0x26,	 ///< ASTC 8x5, sRGB.
	B_ASTC_SRGB_8x6 = BLOCK_TYPE_START + 0x27,	 ///< ASTC 8x6, sRGB.
	B_ASTC_SRGB_8x8 = BLOCK_TYPE_START + 0x28,	 ///< ASTC 8x8, sRGB.
	B_ASTC_SRGB_10x5 = BLOCK_TYPE_START + 0x29,	 ///< ASTC 10x5, sRGB.
	B_ASTC_SRGB_10x6 = BLOCK_TYPE_START + 0x2A,	 ///< ASTC 10x6, sRGB.
	B_ASTC_SRGB_10x8 = BLOCK_TYPE_START + 0x2B,	 ///< ASTC 10x8, sRGB.
	B_ASTC_SRGB_10x10 = BLOCK_TYPE_START + 0x2C, ///< ASTC 10x10, sRGB.
	B_ASTC_SRGB_12x10 = BLOCK_TYPE_START + 0x2D, ///< ASTC 12x10, sRGB.
	B_ASTC_SRGB_12x12 = BLOCK_TYPE_START + 0x2E, ///< ASTC 12x12, sRGB.
	/// Highest block-compressed id; the family check in `isBlockCompressed` stops here.
	BLOCK_TYPE_END = B_ASTC_SRGB_12x12,

	/// Standard types bases
	// Greyscale
	R8U = ST_GREYSCALE | SC_UINT8,			///< 8-bit unsigned greyscale.
	R8S = ST_GREYSCALE | SC_INT8,			 ///< 8-bit signed greyscale.
	R16U = ST_GREYSCALE | SC_UINT16,		  ///< 16-bit unsigned greyscale.
	R16S = ST_GREYSCALE | SC_INT16,		   ///< 16-bit signed greyscale.
	R16F = ST_GREYSCALE | SC_F16,			 ///< 16-bit floating-point greyscale.
	R32U = ST_GREYSCALE | SC_UINT32,		  ///< 32-bit unsigned greyscale.
	R32S = ST_GREYSCALE | SC_INT32,		   ///< 32-bit signed greyscale.
	R32F = ST_GREYSCALE | SC_F32,			 ///< 32-bit floating-point greyscale.
	R64F = ST_GREYSCALE | SC_F64,			 ///< 64-bit floating-point greyscale.
	// Two-color
	RG8U = ST_RG | SC_UINT8,				  ///< 8-bit unsigned two-color.
	RG8S = ST_RG | SC_INT8,				   ///< 8-bit signed two-color.
	RG16U = ST_RG | SC_UINT16,				///< 16-bit unsigned two-color.
	RG16S = ST_RG | SC_INT16,				 ///< 16-bit signed two-color.
	RG16F = ST_RG | SC_F16,				   ///< 16-bit floating-point two-color.
	RG32U = ST_RG | SC_UINT32,				///< 32-bit unsigned two-color.
	RG32S = ST_RG | SC_INT32,				 ///< 32-bit signed two-color.
	RG32F = ST_RG | SC_F32,				   ///< 32-bit floating-point two-color.
	RG64F = ST_RG | SC_F64,				   ///< 64-bit floating-point two-color.
	// RGB
	RGB8U = ST_RGB | SC_UINT8,				///< 8-bit unsigned RGB.
	RGB8S = ST_RGB | SC_INT8,				 ///< 8-bit signed RGB.
	RGB16U = ST_RGB | SC_UINT16,			  ///< 16-bit unsigned RGB.
	RGB16S = ST_RGB | SC_INT16,			   ///< 16-bit signed RGB.
	RGB16F = ST_RGB | SC_F16,				 ///< 16-bit floating-point RGB.
	RGB32U = ST_RGB | SC_UINT32,			  ///< 32-bit unsigned RGB.
	RGB32S = ST_RGB | SC_INT32,			   ///< 32-bit signed RGB.
	RGB32F = ST_RGB | SC_F32,				 ///< 32-bit floating-point RGB.
	RGB64F = ST_RGB | SC_F64,				 ///< 64-bit floating-point RGB.
	// BGR
	BGR8U = ST_BGR | SC_UINT8,				///< 8-bit unsigned BGR.
	BGR8S = ST_BGR | SC_INT8,				 ///< 8-bit signed BGR.
	BGR16U = ST_BGR | SC_UINT16,			  ///< 16-bit unsigned BGR.
	BGR16S = ST_BGR | SC_INT16,			   ///< 16-bit signed BGR.
	BGR16F = ST_BGR | SC_F16,				 ///< 16-bit floating-point BGR.
	BGR32U = ST_BGR | SC_UINT32,			  ///< 32-bit unsigned BGR.
	BGR32S = ST_BGR | SC_INT32,			   ///< 32-bit signed BGR.
	BGR32F = ST_BGR | SC_F32,				 ///< 32-bit floating-point BGR.
	BGR64F = ST_BGR | SC_F64,				 ///< 64-bit floating-point BGR.
	// RGBA
	RGBA8U = ST_RGBA | SC_UINT8,			  ///< 8-bit unsigned RGBA.
	RGBA8S = ST_RGBA | SC_INT8,			   ///< 8-bit signed RGBA.
	RGBA16U = ST_RGBA | SC_UINT16,			///< 16-bit unsigned RGBA.
	RGBA16S = ST_RGBA | SC_INT16,			 ///< 16-bit signed RGBA.
	RGBA16F = ST_RGBA | SC_F16,			   ///< 16-bit floating-point RGBA.
	RGBA32U = ST_RGBA | SC_UINT32,			///< 32-bit unsigned RGBA.
	RGBA32S = ST_RGBA | SC_INT32,			 ///< 32-bit signed RGBA.
	RGBA32F = ST_RGBA | SC_F32,			   ///< 32-bit floating-point RGBA.
	RGBA64F = ST_RGBA | SC_F64,			   ///< 64-bit floating-point RGBA.
	// BGRA
	BGRA8U = ST_BGRA | SC_UINT8,			  ///< 8-bit unsigned BGRA.
	BGRA8S = ST_BGRA | SC_INT8,			   ///< 8-bit signed BGRA.
	BGRA16U = ST_BGRA | SC_UINT16,			///< 16-bit unsigned BGRA.
	BGRA16S = ST_BGRA | SC_INT16,			 ///< 16-bit signed BGRA.
	BGRA16F = ST_BGRA | SC_F16,			   ///< 16-bit floating-point BGRA.
	BGRA32U = ST_BGRA | SC_UINT32,			///< 32-bit unsigned BGRA.
	BGRA32S = ST_BGRA | SC_INT32,			 ///< 32-bit signed BGRA.
	BGRA32F = ST_BGRA | SC_F32,			   ///< 32-bit floating-point BGRA.
	BGRA64F = ST_BGRA | SC_F64,			   ///< 64-bit floating-point BGRA.
	// ARGB
	ARGB8U = ST_ARGB | SC_UINT8,			  ///< 8-bit unsigned ARGB.
	ARGB8S = ST_ARGB | SC_INT8,			   ///< 8-bit signed ARGB.
	ARGB16U = ST_ARGB | SC_UINT16,			///< 16-bit unsigned ARGB.
	ARGB16S = ST_ARGB | SC_INT16,			 ///< 16-bit signed ARGB.
	ARGB16F = ST_ARGB | SC_F16,			   ///< 16-bit floating-point ARGB.
	ARGB32U = ST_ARGB | SC_UINT32,			///< 32-bit unsigned ARGB.
	ARGB32S = ST_ARGB | SC_INT32,			 ///< 32-bit signed ARGB.
	ARGB32F = ST_ARGB | SC_F32,			   ///< 32-bit floating-point ARGB.
	ARGB64F = ST_ARGB | SC_F64,			   ///< 64-bit floating-point ARGB.
	/// Special texture types
	INDEXED = SPECIAL_TYPE_START + 0,		 ///< Indexed format.
	RGB565 = INDEXED + 1,					 ///< 16-bit RGB 565.
	RGB555 = RGB565 + 1,					  ///< 16-bit RGB 555.
	RGB444 = RGB555 + 1,					  ///< 16-bit RGB 444.
	RGBA444 = RGB444 + 1,					 ///< 16-bit RGBA 444.
	DEPTH_COMPONENT16 = RGBA444 + 1,		  ///< 16-bit depth component.
	DEPTH_COMPONENT24 = DEPTH_COMPONENT16 + 1,///< 24-bit depth component.
	DEPTH_COMPONENT32 = DEPTH_COMPONENT24 + 1,///< 32-bit depth component.
	DEPTH_COMPONENT32F = DEPTH_COMPONENT32 + 1,///< 32-bit floating-point depth component.
	DEPTH24_STENCIL8 = DEPTH_COMPONENT32F + 1,///< 24-bit depth + 8-bit stencil.
	DEPTH32F_STENCIL8 = DEPTH24_STENCIL8 + 1, ///< 32-bit floating-point depth + 8-bit stencil.
	STENCIL_INDEX8 = DEPTH32F_STENCIL8 + 1,	///< 8-bit stencil index.
	/**
	 * @brief 32-bit packed `R10G10B10A2` UNORM: 10-bit red, green and blue in the low 30 bits,
	 *        2-bit alpha in the top two.
	 *
	 * The one standard colour format that cannot be spelled `ST_<channels> | SC_<component>`,
	 * because its channels are not one width: a packed special like `RGB565`. It is a
	 * render-target and presentation format - the post chain's 10-bit output and the opt-in
	 * 10-bit swapchain (`docs/graphics/RENDERING_ROADMAP.md` §5.7) - and has no `PixelFormat`
	 * decode type. The same packing is `DXGI_FORMAT_R10G10B10A2_UNORM`,
	 * `VK_FORMAT_A2B10G10R10_UNORM_PACK32` and `GL_RGB10_A2`.
	 */
	RGB10A2U = STENCIL_INDEX8 + 1
};

/**
 * @brief Reports whether a format stores texels in fixed-size compressed blocks.
 * @param format The pixel format.
 * @return True for DXTn, BC4-BC7, ETC1/ETC2/EAC and ASTC.
 *
 * A block-compressed format has no meaningful "bytes per pixel": its unit of addressing is the
 * block, which is where `blockCompressionLayout` comes in. Callers that only want the yes/no
 * answer - a mip-chain walker deciding whether to round up to a block - use this.
 */
inline constexpr bool isBlockCompressed(Format format) noexcept {
if (format == Format::B_DXT1 || format == Format::B_DXT3 || format == Format::B_DXT5) {
return true;
}
const unsigned value = static_cast<unsigned>(format);
return value >= static_cast<unsigned>(Format::BLOCK_TYPE_START) &&
   value <= static_cast<unsigned>(Format::BLOCK_TYPE_END);
}

/**
 * @struct BlockCompressionLayout
 * @brief How one compressed block is shaped and how many bytes it occupies.
 */
struct BlockCompressionLayout {
uint8_t blockWidth; ///< Block width in texels (4 for BCn and ETC/EAC, footprint for ASTC).
uint8_t blockHeight; ///< Block height in texels.
uint8_t byteSize; ///< Encoded block size in bytes (8 or 16).
bool srgb; ///< True when the format carries sRGB-encoded colour.
};

/**
 * @brief Returns the block geometry of a block-compressed format.
 * @param format The pixel format.
 * @return The block layout, or all-zeroes for a format that is not block-compressed.
 *
 * This is the single table the DDS/PKM/ASTC readers, the three graphics backends and the tests
 * all consult. Duplicating it is how an 8-byte BC4 block ends up uploaded as a 16-byte BC5 one.
 */
inline constexpr BlockCompressionLayout blockCompressionLayout(Format format) noexcept {
switch (format) {
// S3TC. BC1 packs colour only; BC2/BC3 carry alpha, hence twice the block.
case Format::B_BC1: return { 4, 4, 8, false };
case Format::B_BC2: return { 4, 4, 16, false };
case Format::B_BC3: return { 4, 4, 16, false };
// BPTC. BC4/BC5 are 8/16 bytes; BC6H/BC7 always 16.
case Format::B_BC4U:
case Format::B_BC4S: return { 4, 4, 8, false };
case Format::B_BC5U:
case Format::B_BC5S: return { 4, 4, 16, false };
case Format::B_BC6H_U:
case Format::B_BC6H_S:
case Format::B_BC7U: return { 4, 4, 16, false };
case Format::B_BC7S: return { 4, 4, 16, true };
// ETC1/ETC2 RGB packs into 8 bytes; the alpha variants add a second 8-byte sub-block.
case Format::B_ETC1_RGB8:
case Format::B_ETC2_RGB8:
case Format::B_ETC2_RGB8A1:
case Format::B_ETC2_SRGB8A1: return { 4, 4, 8, false };
case Format::B_ETC2_SRGB8: return { 4, 4, 8, true };
case Format::B_ETC2_RGBA8: return { 4, 4, 16, false };
case Format::B_ETC2_SRGB8A8: return { 4, 4, 16, true };
// EAC is ETC's single/dual channel corner: R11 one block, RG11 two.
		case Format::B_EAC_R11U:
		case Format::B_EAC_R11S: return { 4, 4, 8, false };
		case Format::B_EAC_RG11U:
		case Format::B_EAC_RG11S: return { 4, 4, 16, false };
		// ASTC: 16 bytes regardless of footprint; only the texel coverage changes.
		case Format::B_ASTC_4x4: return { 4, 4, 16, false };
		case Format::B_ASTC_5x4: return { 5, 4, 16, false };
		case Format::B_ASTC_5x5: return { 5, 5, 16, false };
		case Format::B_ASTC_6x5: return { 6, 5, 16, false };
		case Format::B_ASTC_6x6: return { 6, 6, 16, false };
		case Format::B_ASTC_8x5: return { 8, 5, 16, false };
		case Format::B_ASTC_8x6: return { 8, 6, 16, false };
		case Format::B_ASTC_8x8: return { 8, 8, 16, false };
		case Format::B_ASTC_10x5: return { 10, 5, 16, false };
		case Format::B_ASTC_10x6: return { 10, 6, 16, false };
		case Format::B_ASTC_10x8: return { 10, 8, 16, false };
		case Format::B_ASTC_10x10: return { 10, 10, 16, false };
		case Format::B_ASTC_12x10: return { 12, 10, 16, false };
		case Format::B_ASTC_12x12: return { 12, 12, 16, false };
		case Format::B_ASTC_SRGB_4x4: return { 4, 4, 16, true };
		case Format::B_ASTC_SRGB_5x4: return { 5, 4, 16, true };
		case Format::B_ASTC_SRGB_5x5: return { 5, 5, 16, true };
		case Format::B_ASTC_SRGB_6x5: return { 6, 5, 16, true };
		case Format::B_ASTC_SRGB_6x6: return { 6, 6, 16, true };
		case Format::B_ASTC_SRGB_8x5: return { 8, 5, 16, true };
		case Format::B_ASTC_SRGB_8x6: return { 8, 6, 16, true };
		case Format::B_ASTC_SRGB_8x8: return { 8, 8, 16, true };
		case Format::B_ASTC_SRGB_10x5: return { 10, 5, 16, true };
		case Format::B_ASTC_SRGB_10x6: return { 10, 6, 16, true };
		case Format::B_ASTC_SRGB_10x8: return { 10, 8, 16, true };
		case Format::B_ASTC_SRGB_10x10: return { 10, 10, 16, true };
		case Format::B_ASTC_SRGB_12x10: return { 12, 10, 16, true };
		case Format::B_ASTC_SRGB_12x12: return { 12, 12, 16, true };
		default: return { 0, 0, 0, false };
	}
}

/**
 * @brief Returns the byte size of one mip level of a block-compressed surface.
 * @param format Block-compressed format.
 * @param width Level width in texels.
 * @param height Level height in texels.
 * @return Encoded size in bytes, or 0 when @p format is not block-compressed.
 *
 * Partial blocks at the right and bottom edges are stored in full: a 1x1 ETC2 image still costs
 * one 8-byte block. Forgetting that rounding is the classic off-by-one that shifts every
 * subsequent mip in the chain by eight bytes.
 */
inline constexpr std::size_t compressedLevelByteSize(Format format, unsigned width, unsigned height) noexcept {
	const BlockCompressionLayout layout = blockCompressionLayout(format);
	if (layout.byteSize == 0) {
		return 0;
	}
	const std::size_t blocksX = (static_cast<std::size_t>(width) + layout.blockWidth - 1) / layout.blockWidth;
	const std::size_t blocksY = (static_cast<std::size_t>(height) + layout.blockHeight - 1) / layout.blockHeight;
	return blocksX * blocksY * layout.byteSize;
}

/**
 * @brief Reports whether a format's colour channels are sRGB-encoded.
 * @param format The pixel format.
 * @return True for the explicit sRGB block formats.
 *
 * The non-block standard formats deliberately have no sRGB variants: they are uploaded through
 * `translateToInternalFormat`, and an sRGB *view* of them is a texture-view decision rather than
 * a storage format. Block formats embed it because the encoder had to pick one at compress time.
 */
inline constexpr bool isSrgbFormat(Format format) noexcept {
	return blockCompressionLayout(format).srgb;
}

/**
 * @brief Retrieve the size in bytes of a pixel for a given format.
 *
 * @param format The pixel format.
 * @return The size in bytes of a pixel.
 */
inline constexpr std::size_t pixelByteSize(Format format) {
	switch (format) {
		case Format::DEPTH_COMPONENT16: return sizeof(uint16_t);
		case Format::DEPTH_COMPONENT24: return 3;
		case Format::DEPTH_COMPONENT32: return sizeof(uint32_t);
		case Format::DEPTH_COMPONENT32F: return sizeof(uint32_t);
		case Format::DEPTH24_STENCIL8: return sizeof(uint32_t);
		case Format::DEPTH32F_STENCIL8: return sizeof(uint32_t)+sizeof(uint8_t);
		case Format::STENCIL_INDEX8: return sizeof(uint8_t);
		case Format::R8U: return sizeof(uint8_t);
		case Format::R8S: return sizeof(int8_t);
		case Format::R16U: return sizeof(uint16_t);
		case Format::R16S: return sizeof(int16_t);
		case Format::R16F: return sizeof(uint16_t);
		case Format::R32U: return sizeof(uint32_t);
		case Format::R32S: return sizeof(int32_t);
		case Format::R32F: return sizeof(float);
		case Format::R64F: return sizeof(double);
		case Format::RG8U: return 2*sizeof(uint8_t);
		case Format::RG8S: return 2*sizeof(int8_t);
		case Format::RG16U: return 2*sizeof(uint16_t);
		case Format::RG16S: return 2*sizeof(int16_t);
		case Format::RG16F: return 2*sizeof(uint16_t);
		case Format::RG32U: return 2*sizeof(uint32_t);
		case Format::RG32S: return 2*sizeof(int32_t);
		case Format::RG32F: return 2*sizeof(float);
		case Format::RG64F: return 2*sizeof(double);
		case Format::RGB8U: return 3*sizeof(uint8_t);
		case Format::RGB8S: return 3*sizeof(int8_t);
		case Format::RGB16U: return 3*sizeof(uint16_t);
		case Format::RGB16S: return 3*sizeof(int16_t);
		case Format::RGB16F: return 3*sizeof(uint16_t);
		case Format::RGB32U: return 3*sizeof(uint32_t);
		case Format::RGB32S: return 3*sizeof(int32_t);
		case Format::RGB32F: return 3*sizeof(float);
		case Format::RGB64F: return 3*sizeof(double);
		case Format::BGR8U: return 3*sizeof(uint8_t);
		case Format::BGR8S: return 3*sizeof(int8_t);
		case Format::BGR16U: return 3*sizeof(uint16_t);
		case Format::BGR16S: return 3*sizeof(int16_t);
		case Format::BGR16F: return 3*sizeof(uint16_t);
		case Format::BGR32U: return 3*sizeof(uint32_t);
		case Format::BGR32S: return 3*sizeof(int32_t);
		case Format::BGR32F: return 3*sizeof(float);
		case Format::BGR64F: return 3*sizeof(double);
		case Format::RGBA8U: return 4*sizeof(uint8_t);
		case Format::RGBA8S: return 4*sizeof(int8_t);
		case Format::RGBA16U: return 4*sizeof(uint16_t);
		case Format::RGBA16S: return 4*sizeof(int16_t);
		case Format::RGBA16F: return 4*sizeof(uint16_t);
		case Format::RGBA32U: return 4*sizeof(uint32_t);
		case Format::RGBA32S: return 4*sizeof(int32_t);
		case Format::RGBA32F: return 4*sizeof(float);
		case Format::RGBA64F: return 4*sizeof(double);
		case Format::BGRA8U: return 4*sizeof(uint8_t);
		case Format::BGRA8S: return 4*sizeof(int8_t);
		case Format::BGRA16U: return 4*sizeof(uint16_t);
		case Format::BGRA16S: return 4*sizeof(int16_t);
		case Format::BGRA16F: return 4*sizeof(uint16_t);
		case Format::BGRA32U: return 4*sizeof(uint32_t);
		case Format::BGRA32S: return 4*sizeof(int32_t);
		case Format::BGRA32F: return 4*sizeof(float);
		case Format::BGRA64F: return 4*sizeof(double);
		case Format::ARGB8U: return 4*sizeof(uint8_t);
		case Format::ARGB8S: return 4*sizeof(int8_t);
		case Format::ARGB16U: return 4*sizeof(uint16_t);
		case Format::ARGB16S: return 4*sizeof(int16_t);
		case Format::ARGB16F: return 4*sizeof(uint16_t);
		case Format::ARGB32U: return 4*sizeof(uint32_t);
		case Format::ARGB32S: return 4*sizeof(int32_t);
		case Format::ARGB32F: return 4*sizeof(float);
		case Format::ARGB64F: return 4*sizeof(double);
		case Format::INDEXED: return sizeof(uint8_t);
		case Format::RGB565: return sizeof(uint16_t);
		case Format::RGB555: return sizeof(uint16_t);
		case Format::RGBA444: return sizeof(uint16_t);
		case Format::RGB10A2U: return sizeof(uint32_t);
		default: return 0;
	}
}

/**
 * @brief Calculates the maximum offset for a blit operation.
 *
 * This function determines the maximum offset that can be used for a blit operation
 * considering the dimensions of the destination, source, and the offsets within them.
 *
 * @param destinationDimensions The dimensions of the destination area.
 * @param sourceDimensions	  The dimensions of the source area.
 * @param destinationOffset	 The offset within the destination area.
 * @param sourceOffset		  The offset within the source area.
 * @param dimensionsFromOffset  The dimensions starting from the specified offsets.
 * @return A glm::uvec2 representing the maximum offset for the blit operation.
 */
inline constexpr const glm::uvec2 calculateMaximumOffsetForBlit(const glm::uvec2& destinationDimensions, const glm::uvec2& sourceDimensions, const glm::uvec2& destinationOffset, const glm::uvec2& sourceOffset, const glm::uvec2& dimensionsFromOffset) {
	const unsigned dstMaxX = std::min(destinationDimensions.x,dimensionsFromOffset.x+destinationOffset.x);
	const unsigned dstMaxY = std::min(destinationDimensions.x,dimensionsFromOffset.y+destinationOffset.y);
	const unsigned srcMaxX = std::min(sourceDimensions.x,dimensionsFromOffset.x+sourceOffset.x);
	const unsigned srcMaxY = std::min(sourceDimensions.y,dimensionsFromOffset.y+sourceOffset.y);
	const unsigned maxX = std::min(srcMaxX-sourceOffset.x,dstMaxX-destinationOffset.x);
	const unsigned maxY = std::min(srcMaxY-sourceOffset.y,dstMaxY-destinationOffset.y);
	return glm::uvec2(maxX,maxY);
}

/**
 * @brief Converts 2D coordinates to a linear index.
 *
 * This function computes the linear index for a given 2D coordinate (x, y) in a
 * 2D array with a specified width.
 *
 * @param width The width of the 2D array.
 * @param x	 The x-coordinate in the 2D array.
 * @param y	 The y-coordinate in the 2D array.
 * @return The linear index corresponding to the 2D coordinate (x, y).
 */
inline constexpr unsigned toLinearIndex(unsigned width, unsigned x, unsigned y) {
	return (width*y)+x;
}

/**
 * @brief Concept defining the requirements for a Pixel type.
 *
 * This concept ensures that a type can interact with kernel space for
 * image processing, including conversions to and from kernel formats.
 *
 * @tparam T The type that satisfies the concept requirements.
 *
 * Requirements:
 * - Must define a static member `FMT_ID` of type `Format` representing
 *   the pixel format.
 * - Must provide a method `fromKernel` to convert from a kernel-space
 *   representation to the pixel type.
 * - Must provide a method `fromKernelDithered` to convert from a kernel-space
 *   representation to the pixel type with dithering support.
 * - Must provide a method `toKernel` to convert from the pixel type to a
 *   kernel-space representation.
 *
 * Example:
 * @code
 * class MyPixel {
 * public:
 *	 static constexpr Format FMT_ID = Format::RGB8U;
 *
 *	 void fromKernel(const glm::fvec4& fvec);
 *	 void fromKernelDithered(const glm::fvec4& fvec, const glm::uvec2& uvec);
 *	 void toKernel(glm::fvec4& outFvec) const;
 * };
 *
 * static_assert(PixelConcept<MyPixel>, "MyPixel must satisfy PixelConcept.");
 * @endcode
 *
 * The methods must satisfy the following signatures:
 * - `void T::fromKernel(const glm::fvec4& fvec);`
 *   Converts from a kernel representation (floating-point RGBA) to the pixel type.
 * - `void T::fromKernelDithered(const glm::fvec4& fvec, const glm::uvec2& uvec);`
 *   Converts from a kernel representation (floating-point RGBA) to the pixel type
 *   with dithering applied based on pixel position.
 * - `void T::toKernel(glm::fvec4& outFvec) const;`
 *   Converts the pixel type to a kernel representation (floating-point RGBA).
 * - `static constexpr Format T::FMT_ID;`
 *   A compile-time constant representing the pixel's format.
 */
template <typename T> concept PixelConcept = requires(T t, const glm::fvec4& fvec, const glm::uvec2& uvec, glm::fvec4& outFvec) {
	// Check for fromKernel method
	{ t.fromKernel(fvec) } -> std::same_as<void>;

	// Check for fromKernelDithered method
	{ t.fromKernelDithered(fvec, uvec) } -> std::same_as<void>;

	// Check for toKernel method
	{ t.toKernel(outFvec) } -> std::same_as<void>;

	// Check for FMT_ID static member with type Format
	requires std::is_same_v<decltype(T::FMT_ID), const Format>;
};

/**
 * @brief A non-owning, type-erased view of image data.
 * * This structure provides a lightweight abstraction for interacting with raw image buffers
 * without requiring ownership or a specific pixel type. It is designed for performance-critical
 * paths, avoiding virtual method overhead (vtable) and heap allocations.
 * * @note Because ImageView does not own the underlying memory, the user is responsible
 * for ensuring the lifetime of the @ref data pointer exceeds the lifetime of the view.
 */
struct ImageView {
	/**
	 * @brief Pointer to the start of the raw image pixel data.
	 * * The interpretation of this data is determined by the @ref format member.
	 */
	const void* data;

	/**
	 * @brief The horizontal extent of the image in pixels.
	 */
	unsigned width;

	/**
	 * @brief The vertical extent of the image in pixels.
	 */
	unsigned height;

	/**
	 * @brief The amount of bytes each scanline consists of.
	 */
	unsigned stride;

	/**
	 * @brief The pixel format of the data.
	 * * Defines how the bytes at @ref data should be interpreted (e.g., bit depth,
	 * color channels, and component types).
	 */
	Format format;
};

/**
 * @brief Enumeration for texture filtering modes.
 */
enum class TextureFiltering : uint8_t {
	NEAREST_NEIGHBOUR, /**< Nearest neighbor filtering. */
	DITHERED,		  /**< Dithered filtering. */
	THREE_POINT,	   /**< Three-point filtering. */
	BILINEAR		   /**< Bilinear filtering. */
};

/**
 * @brief Enumeration for alpha blending modes.
 */
enum class AlphaBlending : uint8_t {
	ALPHA_TESTING,  /**< Alpha testing. */
	ALPHA_DITHERING,/**< Alpha dithering / Screen-door transparency / Stipled alpha. */
	ALPHA_BLENDING  /**< Alpha blending. */
};

/**
 * @brief Enumeration for texture wrapping modes.
 */
enum class Wrap : uint8_t {
	REPEAT,		  /**< Repeat the texture. */
	MIRRORED_REPEAT, /**< Mirror and repeat the texture. */
	CLAMP_TO_EDGE,   /**< Clamp to the edge of the texture. */
	CLAMP_TO_BORDER  /**< Clamp to a border colour. */
};

}
}
}
#endif // EUPHIMAGETYPE_H
