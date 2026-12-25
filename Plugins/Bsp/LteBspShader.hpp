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
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace Lotte {
namespace Bsp {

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

	/** @brief True when this shader marks a non-drawable surface (sky or tool brush). */
	[[nodiscard]] bool isSkipped() const noexcept
	{
		return sky || nodraw;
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
