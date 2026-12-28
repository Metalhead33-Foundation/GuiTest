/**
 * @file LteBspShader.cpp
 * @brief Clean-room parser for IBSP `.shader` material scripts.
 */
#include <Bsp/LteBspShader.hpp>
#include <algorithm>
#include <cctype>
#include <vector>

namespace Lotte {
namespace Bsp {
namespace {

/// @brief Maximum `q3map_baseshader` inheritance hops followed during @ref BspShaderTable::resolve.
constexpr std::size_t kMaxBaseShaderDepth = 8u;

/// @brief Lowercases an ASCII string view into a new string.
std::string toLowerAscii(std::string_view text)
{
	std::string out(text.size(), '\0');
	for (std::size_t i = 0; i < text.size(); ++i)
		out[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(text[i])));
	return out;
}

/// @brief True when a stage image token is a built-in engine keyword rather than a file path.
bool isSpecialImageToken(std::string_view token) noexcept
{
	return token.empty() || token.front() == '$' || token.front() == '*';
}

/// @brief Parses a `blendFunc` directive line into a @ref BspBlendMode.
BspBlendMode parseBlendFunc(const std::vector<std::string>& tokens)
{
	if (tokens.size() == 2u) {
		const std::string arg = toLowerAscii(tokens[1]);
		if (arg == "blend")
			return BspBlendMode::Alpha;
		if (arg == "add")
			return BspBlendMode::Additive;
		if (arg == "filter")
			return BspBlendMode::Multiply;
		return BspBlendMode::Opaque;
	}
	if (tokens.size() >= 3u) {
		const std::string src = toLowerAscii(tokens[1]);
		const std::string dst = toLowerAscii(tokens[2]);
		if (src == "gl_src_alpha" && dst == "gl_one_minus_src_alpha")
			return BspBlendMode::Alpha;
		if (src == "gl_one" && dst == "gl_one")
			return BspBlendMode::Additive;
		if (src == "gl_src_alpha" && dst == "gl_one")
			return BspBlendMode::AdditiveAlpha;
		if ((src == "gl_dst_color" && dst == "gl_zero") ||
			(src == "gl_zero" && dst == "gl_src_color") ||
			(src == "gl_dst_color" && dst == "gl_src_color"))
			return BspBlendMode::Multiply;
		if (src == "gl_zero" && dst == "gl_one_minus_src_color")
			return BspBlendMode::InverseMultiply;
		if (src == "gl_one" && dst == "gl_zero")
			return BspBlendMode::Opaque;
	}
	return BspBlendMode::Opaque;
}

/// @brief Parses an `alphaFunc` operand into a @ref BspAlphaFunc.
BspAlphaFunc parseAlphaFunc(std::string_view token)
{
	const std::string lower = toLowerAscii(token);
	if (lower == "gt0")
		return BspAlphaFunc::Gt0;
	if (lower == "lt128")
		return BspAlphaFunc::Lt128;
	if (lower == "ge128")
		return BspAlphaFunc::Ge128;
	return BspAlphaFunc::None;
}

/// @brief Strips `//` and `/* ... */` comments and tokenizes a `.shader` document line by line.
///
/// Braces `{` and `}` are always emitted as standalone tokens so scripts with `{` attached to a
/// directive or name still parse cleanly.
struct TokenizedLine {
	std::vector<std::string> tokens;
};

std::vector<TokenizedLine> tokenizeShader(std::string_view text)
{
	std::vector<TokenizedLine> lines;
	TokenizedLine current;
	std::string token;
	bool inBlockComment = false;
	bool inQuotes = false;

	const auto flushToken = [&]() {
		if (!token.empty()) {
			current.tokens.push_back(std::move(token));
			token.clear();
		}
	};
	const auto flushLine = [&]() {
		flushToken();
		if (!current.tokens.empty()) {
			lines.push_back(std::move(current));
			current.tokens.clear();
		}
	};

	const std::size_t n = text.size();
	for (std::size_t i = 0; i < n; ++i) {
		const char c = text[i];
		if (inBlockComment) {
			if (c == '*' && i + 1u < n && text[i + 1u] == '/') {
				inBlockComment = false;
				++i;
			}
			continue;
		}
		if (inQuotes) {
			if (c == '"') {
				inQuotes = false;
				flushToken();
			} else if (c == '\r' || c == '\n') {
				inQuotes = false;
				flushLine();
			} else {
				token.push_back(c);
			}
			continue;
		}
		if (c == '/' && i + 1u < n && text[i + 1u] == '/') {
			flushLine();
			while (i < n && text[i] != '\n')
				++i;
			continue;
		}
		if (c == '/' && i + 1u < n && text[i + 1u] == '*') {
			flushToken();
			inBlockComment = true;
			++i;
			continue;
		}
		if (c == '\r' || c == '\n') {
			flushLine();
			continue;
		}
		if (c == '"') {
			flushToken();
			inQuotes = true;
			continue;
		}
		if (c == '{' || c == '}') {
			flushLine();
			TokenizedLine braceLine;
			braceLine.tokens.emplace_back(1u, c);
			lines.push_back(std::move(braceLine));
			continue;
		}
		if (std::isspace(static_cast<unsigned char>(c))) {
			flushToken();
			continue;
		}
		token.push_back(c);
	}
	flushLine();
	return lines;
}

} // namespace

std::string BspShaderTable::normalizeKey(std::string_view name)
{
	std::string out;
	out.reserve(name.size());
	for (const char c : name) {
		const char ch = (c == '\\') ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		if (out.empty() && ch == '/')
			continue;
		out.push_back(ch);
	}
	return out;
}

std::string BspShaderTable::normalizeImagePath(std::string_view path)
{
	std::string out;
	out.reserve(path.size());
	for (const char c : path) {
		const char ch = (c == '\\') ? '/' : c;
		if (out.empty() && ch == '/')
			continue;
		out.push_back(ch);
	}
	const std::size_t slash = out.find_last_of('/');
	const std::size_t dot = out.find_last_of('.');
	if (dot != std::string::npos && (slash == std::string::npos || dot > slash))
		out.erase(dot);
	return out;
}

void BspShaderTable::parse(std::string_view text)
{
	struct StageInfo {
		std::string image;
		bool isLightmap = false;
		BspBlendMode blendMode = BspBlendMode::Opaque;
		bool hasBlendFunc = false;
		BspAlphaFunc alphaFunc = BspAlphaFunc::None;
		bool depthWrite = false;
	};

	const std::vector<TokenizedLine> lines = tokenizeShader(text);
	int depth = 0;
	std::string pendingName;
	std::string activeKey;
	BspShaderInfo activeInfo;
	std::string editorImage;
	std::string implicitMap;
	BspBlendMode implicitBlendMode = BspBlendMode::Opaque;
	BspAlphaFunc implicitAlphaFunc = BspAlphaFunc::None;
	StageInfo currentStage;
	std::size_t stageCount = 0u;

	const auto resetActiveState = [&]() {
		editorImage.clear();
		implicitMap.clear();
		implicitBlendMode = BspBlendMode::Opaque;
		implicitAlphaFunc = BspAlphaFunc::None;
		currentStage = StageInfo {};
		stageCount = 0u;
	};

	const auto commitStage = [&]() {
		activeInfo.hasStages = true;
		if (activeInfo.diffuseMap.empty() && !currentStage.image.empty())
			activeInfo.diffuseMap = currentStage.image;
		// Only stage 0 blends against the framebuffer behind the surface; later stages
		// (e.g. a diffuse map blended over a `$lightmap` stage with `blendFunc filter`)
		// combine within the shader itself and must not make an opaque wall transparent.
		if (stageCount == 0u) {
			if (!currentStage.isLightmap) {
				activeInfo.blendMode = currentStage.blendMode;
				activeInfo.alphaFunc = currentStage.alphaFunc;
				if (currentStage.depthWrite) {
					activeInfo.hasExplicitDepthWrite = true;
					activeInfo.depthWrite = true;
				}
			}
		} else {
			if (activeInfo.alphaFunc == BspAlphaFunc::None &&
				currentStage.alphaFunc != BspAlphaFunc::None &&
				!currentStage.isLightmap) {
				activeInfo.alphaFunc = currentStage.alphaFunc;
			}
		}
		++stageCount;
		currentStage = StageInfo {};
	};

	const auto commitActive = [&]() {
		if (activeKey.empty())
			return;
		if (activeInfo.diffuseMap.empty()) {
			if (!implicitMap.empty())
				activeInfo.diffuseMap = implicitMap;
			else if (!editorImage.empty())
				activeInfo.diffuseMap = editorImage;
		}
		if (!activeInfo.hasStages) {
			if (implicitBlendMode != BspBlendMode::Opaque)
				activeInfo.blendMode = implicitBlendMode;
			if (implicitAlphaFunc != BspAlphaFunc::None)
				activeInfo.alphaFunc = implicitAlphaFunc;
		}
		if (!activeInfo.hasExplicitDepthWrite)
			activeInfo.depthWrite = (activeInfo.blendMode == BspBlendMode::Opaque);
		entries_[activeKey] = std::move(activeInfo);
		activeKey.clear();
		activeInfo = BspShaderInfo {};
		resetActiveState();
	};

	for (const TokenizedLine& line : lines) {
		if (line.tokens.empty())
			continue;
		const std::string& first = line.tokens[0];
		if (first == "{") {
			if (depth == 0) {
				activeKey = normalizeKey(pendingName);
				activeInfo = BspShaderInfo {};
				resetActiveState();
			} else if (depth == 1) {
				currentStage = StageInfo {};
			}
			++depth;
			continue;
		}
		if (first == "}") {
			if (depth == 2)
				commitStage();
			if (depth > 0)
				--depth;
			if (depth == 0) {
				commitActive();
				pendingName.clear();
			}
			continue;
		}
		if (depth == 0) {
			pendingName = first;
			continue;
		}
		if (activeKey.empty())
			continue;

		const std::string keyword = toLowerAscii(first);
		if (depth == 1) {
			if (keyword == "surfaceparm" && line.tokens.size() >= 2u) {
				const std::string parm = toLowerAscii(line.tokens[1]);
				if (parm == "sky")
					activeInfo.sky = true;
				else if (parm == "nodraw" || parm == "hint" || parm == "skip")
					activeInfo.nodraw = true;
				else if (parm == "trans" || parm == "water" || parm == "slime" ||
						 parm == "lava" || parm == "alphashadow") {
					activeInfo.translucent = true;
					if (parm == "water")
						activeInfo.water = true;
				}
			} else if (keyword == "skyparms") {
				activeInfo.sky = true;
			} else if (keyword == "polygonoffset") {
				activeInfo.polygonOffset = true;
			} else if (keyword == "sort" && line.tokens.size() >= 2u) {
				if (toLowerAscii(line.tokens[1]) == "decal")
					activeInfo.sortDecal = true;
			} else if (keyword == "cull" && line.tokens.size() >= 2u) {
				const std::string mode = toLowerAscii(line.tokens[1]);
				if (mode == "none" || mode == "disable" || mode == "twosided")
					activeInfo.cull = BspCullMode::None;
				else if (mode == "back" || mode == "backsided")
					activeInfo.cull = BspCullMode::Back;
				else if (mode == "front" || mode == "frontsided")
					activeInfo.cull = BspCullMode::Front;
			} else if (keyword == "qer_editorimage" && line.tokens.size() >= 2u) {
				if (!isSpecialImageToken(line.tokens[1]))
					editorImage = normalizeImagePath(line.tokens[1]);
			} else if (keyword == "implicitmap" && line.tokens.size() >= 2u) {
				if (line.tokens[1] == "-")
					implicitMap = normalizeImagePath(pendingName);
				else if (!isSpecialImageToken(line.tokens[1]))
					implicitMap = normalizeImagePath(line.tokens[1]);
			} else if (keyword == "implicitmask" && line.tokens.size() >= 2u) {
				if (line.tokens[1] == "-")
					implicitMap = normalizeImagePath(pendingName);
				else if (!isSpecialImageToken(line.tokens[1]))
					implicitMap = normalizeImagePath(line.tokens[1]);
				implicitAlphaFunc = BspAlphaFunc::Ge128;
			} else if (keyword == "implicitblend" && line.tokens.size() >= 2u) {
				if (line.tokens[1] == "-")
					implicitMap = normalizeImagePath(pendingName);
				else if (!isSpecialImageToken(line.tokens[1]))
					implicitMap = normalizeImagePath(line.tokens[1]);
				implicitBlendMode = BspBlendMode::Alpha;
			} else if (keyword == "q3map_baseshader" && line.tokens.size() >= 2u) {
				activeInfo.baseShader = normalizeKey(line.tokens[1]);
			}
		} else if (depth == 2) {
			if ((keyword == "map" || keyword == "clampmap") && line.tokens.size() >= 2u) {
				if (toLowerAscii(line.tokens[1]) == "$lightmap")
					currentStage.isLightmap = true;
				else if (currentStage.image.empty() && !isSpecialImageToken(line.tokens[1]))
					currentStage.image = normalizeImagePath(line.tokens[1]);
			} else if (keyword == "animmap" && line.tokens.size() >= 3u) {
				if (currentStage.image.empty() && !isSpecialImageToken(line.tokens[2]))
					currentStage.image = normalizeImagePath(line.tokens[2]);
			} else if (keyword == "blendfunc" && line.tokens.size() >= 2u) {
				currentStage.blendMode = parseBlendFunc(line.tokens);
				currentStage.hasBlendFunc = true;
			} else if (keyword == "alphafunc" && line.tokens.size() >= 2u) {
				currentStage.alphaFunc = parseAlphaFunc(line.tokens[1]);
			} else if (keyword == "depthwrite") {
				currentStage.depthWrite = true;
			}
		}
	}
}

std::optional<BspShaderInfo> BspShaderTable::resolve(std::string_view name) const
{
	const std::string key = normalizeKey(name);
	const auto it = entries_.find(key);
	if (it == entries_.end())
		return std::nullopt;

	BspShaderInfo result = it->second;
	std::string parentKey = result.baseShader;
	for (std::size_t hop = 0; hop < kMaxBaseShaderDepth && !parentKey.empty(); ++hop) {
		const auto parentIt = entries_.find(parentKey);
		if (parentIt == entries_.end())
			break;
		const BspShaderInfo& parent = parentIt->second;
		if (result.diffuseMap.empty() && !parent.diffuseMap.empty())
			result.diffuseMap = parent.diffuseMap;
		result.sky = result.sky || parent.sky;
		result.nodraw = result.nodraw || parent.nodraw;
		result.polygonOffset = result.polygonOffset || parent.polygonOffset;
		result.sortDecal = result.sortDecal || parent.sortDecal;
		result.translucent = result.translucent || parent.translucent;
		if (result.cull == BspCullMode::Default && parent.cull != BspCullMode::Default)
			result.cull = parent.cull;
		if (!result.hasStages && result.blendMode == BspBlendMode::Opaque &&
			result.alphaFunc == BspAlphaFunc::None) {
			result.blendMode = parent.blendMode;
			result.alphaFunc = parent.alphaFunc;
			result.hasExplicitDepthWrite = parent.hasExplicitDepthWrite;
			result.depthWrite = result.hasExplicitDepthWrite
				? parent.depthWrite
				: (result.blendMode == BspBlendMode::Opaque);
		}
		parentKey = parent.baseShader;
	}
	return result;
}

} // namespace Bsp
} // namespace Lotte
