#ifndef LTEBSPSHADER_HPP
#define LTEBSPSHADER_HPP
/**
 * @file LteBspShader.hpp
 * @brief Clean-room parser for IBSP `.shader` material scripts: diffuse map resolution and
 *        non-drawable surface parameters (`sky`, `nodraw`, `hint`, `skip`).
 *
 * Many IBSP surfaces name a shader script entry rather than an image file directly (for example,
 * blended terrain sheets, sky shells, and light panels whose `surfaceFlags` in the `.bsp` do not
 * carry the skip bits). This table parses `.shader` text into a lookup map so the culler can
 * skip sky/tool shaders and a renderer can resolve each shader name to its base diffuse image
 * path.
 *
 * The parser is pure text over `std::string_view`: it touches no filesystem, no GPU and no image
 * decoder, so the unit tests can exercise it directly in memory.
 */
#include <Bsp/BspLib.hpp>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace Lotte {
namespace Bsp {

/** @brief Stage-0 framebuffer blend mode extracted from a `.shader` script. */
enum class BspBlendMode : std::uint8_t {
	Opaque, ///< Standard opaque write (`GL_ONE GL_ZERO` or no `blendFunc`).
	Alpha, ///< Standard alpha blend (`blendFunc blend` / `GL_SRC_ALPHA GL_ONE_MINUS_SRC_ALPHA`).
	Additive, ///< Pure additive blend (`blendFunc add` / `GL_ONE GL_ONE`).
	AdditiveAlpha, ///< Alpha-weighted additive blend (`GL_SRC_ALPHA GL_ONE`).
	Multiply, ///< Multiplicative filter blend (`blendFunc filter` / `GL_DST_COLOR GL_ZERO`).
	InverseMultiply ///< Inverse multiplicative blend (`GL_ZERO GL_ONE_MINUS_SRC_COLOR`).
};

/** @brief Alpha-test comparison function extracted from `alphaFunc` or `implicitMask`. */
enum class BspAlphaFunc : std::uint8_t {
	None, ///< No alpha test cutout.
	Gt0, ///< Pass fragments with alpha > 0 (`alphaFunc GT0`).
	Lt128, ///< Pass fragments with alpha < 0.5 (`alphaFunc LT128`).
	Ge128 ///< Pass fragments with alpha >= 0.5 (`alphaFunc GE128` / `implicitMask`).
};

/** @brief Face culling directive extracted from a `.shader` script's `cull` keyword. */
enum class BspCullMode : std::uint8_t {
	Default, ///< No explicit `cull` directive (engine default).
	Front, ///< `cull front` (Quake 3 default: cull back-facing triangles).
	Back, ///< `cull back` (cull front-facing triangles).
	None ///< `cull none` / `disable` / `twosided` (disable face culling).
};

/**
 * @brief Resolved material facts extracted from one `.shader` script block.
 */
struct BspShaderInfo {
	/// @brief Extensionless image path of the base diffuse texture (normalized `/` separators),
	///        or empty when the shader names no usable image.
	std::string diffuseMap;
	/// @brief Name of the parent shader named by `q3map_baseshader` (normalized key), or empty.
	std::string baseShader;
	/// @brief True when the shader declares `surfaceparm sky` or `skyparms`.
	bool sky = false;
	/// @brief True when the shader declares `surfaceparm nodraw`, `hint` or `skip`.
	bool nodraw = false;
	/// @brief Framebuffer blend mode of stage 0 (or `implicitBlend`).
	BspBlendMode blendMode = BspBlendMode::Opaque;
	/// @brief Alpha-test cutout mode (`alphaFunc` or `implicitMask`).
	BspAlphaFunc alphaFunc = BspAlphaFunc::None;
	/// @brief Face culling mode declared by `cull`.
	BspCullMode cull = BspCullMode::Default;
	/// @brief True when the shader declares `polygonOffset`.
	bool polygonOffset = false;
	/// @brief True when the shader declares `sort decal`.
	bool sortDecal = false;
	/// @brief True when the shader declares `surfaceparm trans`, `water`, `slime`, `lava` or `alphashadow`.
	bool translucent = false;
	/// @brief True when the shader declares `surfaceparm water`.
	bool water = false;
	/// @brief True when stage 0 explicitly specified `depthWrite`.
	bool hasExplicitDepthWrite = false;
	/// @brief Whether the surface writes depth (defaults to true for opaque, false for blended).
	bool depthWrite = true;
	/// @brief True when the shader block contained at least one `{ ... }` stage.
	bool hasStages = false;

	/** @brief True when this shader marks a non-drawable surface (sky or tool brush). */
	[[nodiscard]] bool isSkipped() const noexcept
	{
		return sky || nodraw;
	}
	/** @brief True when stage 0 blends against the framebuffer behind the surface. */
	[[nodiscard]] bool isBlended() const noexcept
	{
		return blendMode != BspBlendMode::Opaque;
	}
	/** @brief True when the surface should be rendered with hardware depth bias. */
	[[nodiscard]] bool usesPolygonOffset() const noexcept
	{
		return polygonOffset || sortDecal;
	}
};

/**
 * @brief Lookup table of parsed `.shader` entries, keyed by normalized lowercase shader name.
 *
 * Call @ref parse once per `.shader` file; later calls add to (or override) entries in the same
 * table. @ref resolve follows `q3map_baseshader` chains regardless of the order the files were
 * parsed in.
 */
class MH_BSP_API BspShaderTable {
public:
	/**
	 * @brief Parses one `.shader` script document and merges its entries into the table.
	 * @param text Raw UTF-8/ASCII contents of a `.shader` file.
	 */
	void parse(std::string_view text);

	/** @brief Removes every parsed entry. */
	void clear() noexcept
	{
		entries_.clear();
	}

	/** @brief Number of shader entries currently in the table. */
	[[nodiscard]] std::size_t size() const noexcept
	{
		return entries_.size();
	}

	/** @brief True when the table holds no entries. */
	[[nodiscard]] bool empty() const noexcept
	{
		return entries_.empty();
	}

	/**
	 * @brief Resolves one shader name, following `q3map_baseshader` inheritance if present.
	 * @param name Shader name as stored in `BspTexture::name` (case- and slash-insensitive).
	 * @return The resolved info, or `std::nullopt` when the name is not in the table.
	 */
	[[nodiscard]] std::optional<BspShaderInfo> resolve(std::string_view name) const;

	/**
	 * @brief Normalizes a shader name to a lookup key (lowercase, `/` separators, no leading `/`).
	 * @param name Raw shader name.
	 * @return Normalized key.
	 */
	[[nodiscard]] static std::string normalizeKey(std::string_view name);

	/**
	 * @brief Normalizes a texture path from a shader directive (forward slashes, no leading `/`,
	 *        file extension stripped so a caller can probe `.tga`/`.jpg`/`.png`).
	 * @param path Raw path token from a directive.
	 * @return Normalized extensionless path.
	 */
	[[nodiscard]] static std::string normalizeImagePath(std::string_view path);

private:
	std::unordered_map<std::string, BspShaderInfo> entries_;
};

} // namespace Bsp
} // namespace Lotte

#endif // LTEBSPSHADER_HPP
