#include <Lotte/Asset/LteVisemeMap.hpp>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <sstream>
#include <utility>

namespace Lotte {
namespace Asset {

namespace {

/// @brief One token of an `.lvmap` text: a word, a quoted string, or a punctuator.
struct VisemeMapToken {
	/// @brief What the token is.
	enum class Kind { End, Word, String, LBrace, RBrace, Semicolon };
	Kind kind = Kind::End;   ///< Token kind.
	std::string text;        ///< The word, or the unescaped string.
	std::size_t line = 1;    ///< One-based line the token starts on.
};

/**
 * @brief A tiny scanner for the `.lvmap` text: words, quoted strings, `{`, `}`, `;`, comments.
 *
 * The map is hand-edited text like a `.lss` surface script, so the scanner is the same kind:
 * whitespace is free, `#` starts a comment to the end of the line, and a quoted string may
 * escape its quote or backslash.
 */
class VisemeMapScanner {
public:
	/// @brief Starts a scan of @p text.
	explicit VisemeMapScanner(std::string_view text) : text_(text) {}

	/**
	 * @brief Reads the next token.
	 * @return The token; `Kind::End` at the end of the text.
	 */
	VisemeMapToken next()
	{
		skipSpace();
		VisemeMapToken token;
		token.line = line_;
		if (position_ >= text_.size())
			return token;
		const char current = text_[position_];
		if (current == '{' || current == '}' || current == ';') {
			++position_;
			token.kind = current == '{' ? VisemeMapToken::Kind::LBrace
				: current == '}' ? VisemeMapToken::Kind::RBrace : VisemeMapToken::Kind::Semicolon;
			return token;
		}
		if (current == '"') {
			++position_;
			token.kind = VisemeMapToken::Kind::String;
			while (position_ < text_.size() && text_[position_] != '"') {
				if (text_[position_] == '\\' && position_ + 1 < text_.size())
					++position_;
				token.text.push_back(text_[position_++]);
			}
			if (position_ < text_.size())
				++position_; // the closing quote
			return token;
		}
		token.kind = VisemeMapToken::Kind::Word;
		while (position_ < text_.size()
			   && std::isspace(static_cast<unsigned char>(text_[position_])) == 0
			   && text_[position_] != '{' && text_[position_] != '}'
			   && text_[position_] != ';' && text_[position_] != '"'
			   && text_[position_] != '#') {
			token.text.push_back(text_[position_++]);
		}
		return token;
	}

private:
	/// @brief Skips whitespace and `#` comments.
	void skipSpace()
	{
		while (position_ < text_.size()) {
			if (text_[position_] == '\n') {
				++line_;
				++position_;
				continue;
			}
			if (std::isspace(static_cast<unsigned char>(text_[position_])) != 0) {
				++position_;
				continue;
			}
			if (text_[position_] == '#') {
				while (position_ < text_.size() && text_[position_] != '\n')
					++position_;
				continue;
			}
			break;
		}
	}

	std::string_view text_;      ///< Text being scanned.
	std::size_t position_ = 0;   ///< Current offset.
	std::size_t line_ = 1;       ///< Current one-based line.
};

/// @brief Appends one diagnostic, when the caller asked for them.
void addDiagnostic(std::vector<Lotte::Material::ScriptDiagnostic>* diagnostics,
				   std::size_t line, std::string message)
{
	if (diagnostics == nullptr)
		return;
	Lotte::Material::ScriptDiagnostic diagnostic;
	diagnostic.line = line;
	diagnostic.message = std::move(message);
	diagnostics->push_back(std::move(diagnostic));
}

/// @brief Parses one weight number.
/// @param word Token text.
/// @param out Receives the value.
/// @return False when the word is not a finite number.
bool parseWeight(const std::string& word, float& out)
{
	char* end = nullptr;
	const float value = std::strtof(word.c_str(), &end);
	if (end == word.c_str() || *end != '\0' || !std::isfinite(value))
		return false;
	out = value;
	return true;
}

} // namespace

const VisemeBinding* VisemeMap::find(std::string_view viseme) const noexcept
{
	for (const VisemeBinding& binding : visemes) {
		if (binding.viseme == viseme)
			return &binding;
	}
	return nullptr;
}

bool parseVisemeMap(std::istream& input, VisemeMap& output,
					std::vector<Lotte::Material::ScriptDiagnostic>* diagnostics)
{
	const std::size_t before = diagnostics != nullptr ? diagnostics->size() : 0u;
	std::ostringstream text;
	text << input.rdbuf();
	const std::string body = text.str();

	VisemeMap parsed;
	VisemeMapScanner scanner(body);
	VisemeMapToken token = scanner.next();
	const auto fail = [&](std::size_t line, std::string message) {
		addDiagnostic(diagnostics, line, std::move(message));
		return false;
	};
	while (token.kind != VisemeMapToken::Kind::End) {
		if (token.kind != VisemeMapToken::Kind::Word)
			return fail(token.line, "expected 'face' or 'viseme', found a punctuator or a string");
		if (token.text == "face") {
			const VisemeMapToken name = scanner.next();
			if (name.kind != VisemeMapToken::Kind::String)
				return fail(name.line, "'face' takes one quoted morph-record name");
			parsed.face = name.text;
			token = scanner.next();
			continue;
		}
		if (token.text != "viseme")
			return fail(token.line, "unknown keyword '" + token.text + "'");
		const VisemeMapToken name = scanner.next();
		if (name.kind != VisemeMapToken::Kind::String || name.text.empty())
			return fail(name.line, "'viseme' takes one quoted, non-empty name");
		VisemeBinding binding;
		binding.viseme = name.text;
		if (parsed.find(binding.viseme) != nullptr)
			return fail(name.line, "two blocks define the viseme '" + binding.viseme + "'");
		const VisemeMapToken open = scanner.next();
		if (open.kind != VisemeMapToken::Kind::LBrace)
			return fail(open.line, "expected '{' after the viseme name");
		VisemeMapToken entry = scanner.next();
		while (entry.kind != VisemeMapToken::Kind::RBrace) {
			if (entry.kind != VisemeMapToken::Kind::Word)
				return fail(entry.line, "expected a morph-target name inside the viseme block");
			VisemeWeight weight;
			weight.target = entry.text;
			const VisemeMapToken value = scanner.next();
			if (value.kind != VisemeMapToken::Kind::Word
				|| !parseWeight(value.text, weight.weight))
				return fail(value.line, "expected a weight number after '" + weight.target + "'");
			const VisemeMapToken terminator = scanner.next();
			if (terminator.kind != VisemeMapToken::Kind::Semicolon) {
				return fail(terminator.line,
							"expected ';' after the weight of '" + weight.target + "'");
			}
			binding.weights.push_back(std::move(weight));
			entry = scanner.next();
		}
		parsed.visemes.push_back(std::move(binding));
		token = scanner.next();
	}
	if (diagnostics != nullptr && diagnostics->size() != before)
		return false;
	output = std::move(parsed);
	return true;
}

bool writeVisemeMap(std::ostream& output, const VisemeMap& map)
{
	for (const VisemeBinding& binding : map.visemes) {
		if (binding.viseme.empty())
			return false;
		for (const VisemeWeight& weight : binding.weights) {
			if (weight.target.empty())
				return false;
		}
	}
	output << "# .lvmap - one face rig's viseme map (docs/ASSET_PIPELINE.md section 2.4)\n";
	if (!map.face.empty())
		output << "face \"" << map.face << "\"\n";
	for (const VisemeBinding& binding : map.visemes) {
		output << "viseme \"" << binding.viseme << "\"\n{\n";
		for (const VisemeWeight& weight : binding.weights) {
			std::ostringstream number;
			number.precision(6);
			number << weight.weight;
			output << '\t' << weight.target << ' ' << number.str() << ";\n";
		}
		output << "}\n";
	}
	return static_cast<bool>(output);
}

} // namespace Asset
} // namespace Lotte
