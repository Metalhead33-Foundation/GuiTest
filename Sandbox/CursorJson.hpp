#ifndef SANDBOX_CURSORJSON_HPP
#define SANDBOX_CURSORJSON_HPP
/**
 * @file CursorJson.hpp
 * @brief Reads and writes `Lotte::Gui::CursorMetadata` JSON descriptors.
 *
 * JSON stays in `Sandbox/` rather than `Lib/Lotte/` per `docs/PROCEDURAL.md` §1.
 */
#include <Lotte/Gui/Core/LteCursor.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace Sandbox {

/** @brief Result of parsing one cursor metadata JSON document. */
struct CursorMetadataParseResult {
	/** @brief True when no structural or type errors were encountered. */
	bool ok = false;
	/** @brief Parsed metadata (defaults populated for omitted keys). */
	Lotte::Gui::CursorMetadata metadata;
	/** @brief Human-readable diagnostics describing any errors. */
	std::vector<std::string> problems;
};

/**
 * @brief Parses a JSON document into @ref Lotte::Gui::CursorMetadata.
 *
 * Supported keys: `anchor`, `crawl`, `alphaCrawl`, `alphaThreshold`, `hotspot`
 * (`[x, y]`), `scale`, and `visible`. Unknown keys are tolerated for forward
 * compatibility.
 * @param text UTF-8 JSON source text.
 * @return Parse result with diagnostics on failure.
 */
CursorMetadataParseResult parseCursorMetadataJson(std::string_view text);

/**
 * @brief Serializes @ref Lotte::Gui::CursorMetadata to formatted JSON text.
 * @param metadata Metadata to serialize.
 * @return UTF-8 JSON document.
 */
std::string writeCursorMetadataJson(const Lotte::Gui::CursorMetadata& metadata);

} // namespace Sandbox

#endif // SANDBOX_CURSORJSON_HPP
