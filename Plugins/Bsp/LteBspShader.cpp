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
	const std::vector<TokenizedLine> lines = tokenizeShader(text);
	int depth = 0;
	std::string pendingName;
	std::string activeKey;
	BspShaderInfo activeInfo;
	std::string editorImage;
	std::string implicitMap;

	const auto commitActive = [&]() {
		if (activeKey.empty())
			return;
		if (activeInfo.diffuseMap.empty()) {
			if (!implicitMap.empty())
				activeInfo.diffuseMap = implicitMap;
			else if (!editorImage.empty())
				activeInfo.diffuseMap = editorImage;
		}
		entries_[activeKey] = std::move(activeInfo);
		activeKey.clear();
		activeInfo = BspShaderInfo {};
		editorImage.clear();
		implicitMap.clear();
	};

	for (const TokenizedLine& line : lines) {
		if (line.tokens.empty())
			continue;
		const std::string& first = line.tokens[0];
		if (first == "{") {
			if (depth == 0) {
				activeKey = normalizeKey(pendingName);
				activeInfo = BspShaderInfo {};
				editorImage.clear();
				implicitMap.clear();
			}
			++depth;
			continue;
		}
		if (first == "}") {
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
			} else if (keyword == "skyparms") {
				activeInfo.sky = true;
			} else if (keyword == "qer_editorimage" && line.tokens.size() >= 2u) {
				if (!isSpecialImageToken(line.tokens[1]))
					editorImage = normalizeImagePath(line.tokens[1]);
			} else if (keyword == "implicitmap" && line.tokens.size() >= 2u) {
				if (line.tokens[1] == "-")
					implicitMap = normalizeImagePath(pendingName);
				else if (!isSpecialImageToken(line.tokens[1]))
					implicitMap = normalizeImagePath(line.tokens[1]);
			} else if (keyword == "q3map_baseshader" && line.tokens.size() >= 2u) {
				activeInfo.baseShader = normalizeKey(line.tokens[1]);
			}
		} else if (depth == 2) {
			if ((keyword == "map" || keyword == "clampmap") && line.tokens.size() >= 2u) {
				if (activeInfo.diffuseMap.empty() && !isSpecialImageToken(line.tokens[1]))
					activeInfo.diffuseMap = normalizeImagePath(line.tokens[1]);
			} else if (keyword == "animmap" && line.tokens.size() >= 3u) {
				if (activeInfo.diffuseMap.empty() && !isSpecialImageToken(line.tokens[2]))
					activeInfo.diffuseMap = normalizeImagePath(line.tokens[2]);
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
		parentKey = parent.baseShader;
	}
	return result;
}

} // namespace Bsp
} // namespace Lotte
