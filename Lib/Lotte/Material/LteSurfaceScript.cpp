#include <Lotte/Material/LteSurfaceScript.hpp>
#include <Elvavena/Util/Core/ElvStringUtil.hpp>
#include <algorithm>
#include <charconv>
#include <cctype>
#include <istream>
#include <ostream>
#include <string>
#include <utility>
#include <vector>


namespace Lotte {
namespace Material {

namespace {

/** @brief One lexical token of one line. */
struct Token {
	/// @brief The text, quotes removed.
	std::string text;
	/// @brief Whether it was written as a quoted string.
	bool quoted = false;
};

/**
 * @brief Splits one line into tokens.
 * @param line Line to tokenize, `//` comments included (they are stripped here).
 * @return The tokens in order.
 *
 * Whitespace, commas and semicolons separate tokens - which is what lets a Call of Duty
 * style `Add, InvDestAlpha, One;` and a Quake style `one one` parse the same way. Braces are
 * tokens of their own even without surrounding space. A double-quoted run keeps its spaces
 * and loses its quotes. A `//` outside a string ends the line.
 */
std::vector<Token> tokenize(std::string_view line)
{
	std::vector<Token> tokens;
	std::string currentText;
	bool currentQuoted = false;
	bool inQuote = false;

	const auto flush = [&]() {
		if (!currentText.empty() || currentQuoted) {
			tokens.push_back({ std::move(currentText), currentQuoted });
			currentText.clear();
			currentQuoted = false;
		}
	};

	for (std::size_t index = 0; index < line.size(); ++index) {
		const char character = line[index];
		if (inQuote) {
			if (character == '"') {
				inQuote = false;
				flush();
			} else {
				currentText.push_back(character);
			}
			continue;
		}
		if (character == '"') {
			flush();
			inQuote = true;
			currentQuoted = true;
			continue;
		}
		if (character == '/' && index + 1 < line.size() && line[index + 1] == '/')
			break;
		if (character == '{' || character == '}') {
			flush();
			tokens.push_back({ std::string(1, character), false });
			continue;
		}
		if (character == ' ' || character == '\t' || character == '\r' || character == ','
			|| character == ';') {
			flush();
			continue;
		}
		currentText.push_back(character);
	}
	flush();
	return tokens;
}

/**
 * @brief Parses a floating point token.
 * @param text Token text.
 * @param value Receives the value on success.
 * @return True when the whole token was a number.
 */
bool parseFloat(std::string_view text, float& value)
{
	const char* begin = text.data();
	const char* end = begin + text.size();
	const auto result = std::from_chars(begin, end, value);
	return result.ec == std::errc {} && result.ptr == end;
}

/**
 * @brief Parses an integer token.
 * @param text Token text.
 * @param value Receives the value on success.
 * @return True when the whole token was an integer.
 */
bool parseInt(std::string_view text, int& value)
{
	const char* begin = text.data();
	const char* end = begin + text.size();
	const auto result = std::from_chars(begin, end, value);
	return result.ec == std::errc {} && result.ptr == end;
}

/**
 * @brief Parses a boolean token.
 * @param text Token text.
 * @param value Receives the value on success.
 * @return True when the token was a known boolean spelling.
 */
bool parseBool(std::string_view text, bool& value)
{
	if (Elv::Util::equalsIgnoreCaseAscii(text, "on") || Elv::Util::equalsIgnoreCaseAscii(text, "true")
		|| Elv::Util::equalsIgnoreCaseAscii(text, "yes") || text == "1") {
		value = true;
		return true;
	}
	if (Elv::Util::equalsIgnoreCaseAscii(text, "off") || Elv::Util::equalsIgnoreCaseAscii(text, "false")
		|| Elv::Util::equalsIgnoreCaseAscii(text, "no") || text == "0") {
		value = false;
		return true;
	}
	return false;
}

/**
 * @brief Reports diagnostics and counts them.
 *
 * One instance lives per @ref ScriptParser::parse call; the parser's public state is the
 * resulting vector, and the counter answers "was anything wrong".
 */
struct DiagnosticSink {
	/// @brief Destination vector.
	std::vector<ScriptDiagnostic>& messages;

	/**
	 * @brief Records one problem.
	 * @param line One-based line number.
	 * @param message What is wrong.
	 */
	void report(std::size_t line, std::string message)
	{
		messages.push_back({ line, std::move(message) });
	}
};

/**
 * @brief Tests one keyword against its canonical and legacy spellings.
 * @param token Token to test.
 * @param options Accept/diagnose policy.
 * @param canonical Canonical camel-case spelling.
 * @param legacy Quake spelling accepted as an alias, or empty.
 * @return True when the token names that keyword.
 */
bool matches(const Token& token, const ScriptParseOptions& options, std::string_view canonical,
			 std::string_view legacy = {})
{
	if (token.quoted)
		return false;
	if (Elv::Util::equalsIgnoreCaseAscii(token.text, canonical))
		return true;
	return options.allowLegacyKeywords && !legacy.empty() && Elv::Util::equalsIgnoreCaseAscii(token.text, legacy);
}

/**
 * @brief Parses a waveform written as `<kind> <base> <amplitude> <phase> <frequency>`.
 * @param arguments Tokens after the directive.
 * @param first Index of the waveform's first token.
 * @param wave Receives the waveform.
 * @param problem Receives a message on failure.
 * @return True when the waveform parsed.
 *
 * Missing trailing numbers keep @ref WaveformSpec's defaults, so `wave sine` is legal and
 * means "a unit sine". The literal word `wave` may precede the waveform name (both
 * `uvMod stretch 0.2 wave sine ...` and `uvMod stretch 0.2 sine ...` parse), because Quake's
 * own listings write it in some places and omit it in others.
 */
bool waveformFrom(const std::vector<Token>& arguments, std::size_t first, WaveformSpec& wave,
				  std::string& problem)
{
	if (first < arguments.size() && Elv::Util::equalsIgnoreCaseAscii(arguments[first].text, "wave"))
		++first;
	if (first >= arguments.size()) {
		problem = "wave needs a waveform name (sine, triangle, sawtooth, square)";
		return false;
	}
	if (!parseWaveform(arguments[first].text, wave.kind)) {
		problem = "unknown waveform '" + arguments[first].text + "'";
		return false;
	}
	float* const targets[] { &wave.base, &wave.amplitude, &wave.phase, &wave.frequency };
	std::size_t target = 0;
	for (std::size_t index = first + 1; index < arguments.size() && target < 4; ++index, ++target) {
		if (!parseFloat(arguments[index].text, *targets[target])) {
			problem = "expected a number, found '" + arguments[index].text + "'";
			return false;
		}
	}
	return true;
}

/**
 * @brief Parses `blend`/`blendFunc` arguments into a blend state.
 * @param arguments Tokens after the keyword.
 * @param blend Receives the state.
 * @param problem Receives a message on failure.
 * @return True when the arguments parsed.
 *
 * Three spellings are accepted because three exist in the wild: a preset (`blend alpha`),
 * Quake's op shorthand (`blendFunc add`), and an explicit factor list, either
 * `src dst` (used for both colour and alpha) or `srcColour dstColour srcAlpha dstAlpha`,
 * with an optional blend op anywhere in the list.
 */
bool blendFrom(const std::vector<Token>& arguments, BlendState& blend, std::string& problem)
{
	if (arguments.empty()) {
		problem = "blend needs a preset or a list of blend factors";
		return false;
	}
	if (arguments.size() == 1) {
		BlendPreset preset;
		if (parseBlendPreset(arguments[0].text, preset)) {
			blend = blendStateFor(preset);
			return true;
		}
		Kld::BlendOp op;
		if (parseBlendOp(arguments[0].text, op) && op == Kld::BlendOp::Add) {
			blend = blendStateFor(BlendPreset::Additive);
			return true;
		}
		problem = "unknown blend preset '" + arguments[0].text + "'";
		return false;
	}

	Kld::BlendOp ops[2] { Kld::BlendOp::Add, Kld::BlendOp::Add };
	std::size_t opCount = 0;
	std::vector<Kld::BlendFactor> factors;
	for (const Token& argument : arguments) {
		Kld::BlendOp candidateOp;
		Kld::BlendFactor factor;
		if (parseBlendOp(argument.text, candidateOp)) {
			if (opCount < 2)
				ops[opCount++] = candidateOp;
		} else if (parseBlendFactor(argument.text, factor)) {
			factors.push_back(factor);
		} else {
			problem = "unknown blend factor '" + argument.text + "'";
			return false;
		}
	}
	if (factors.size() != 2 && factors.size() != 4) {
		problem = "blendFunc needs two or four factors";
		return false;
	}
	blend.enabled = true;
	blend.srcColour = factors[0];
	blend.dstColour = factors[1];
	blend.colourOp = ops[0];
	blend.alphaOp = opCount > 1 ? ops[1] : ops[0];
	blend.srcAlpha = factors.size() == 4 ? factors[2] : factors[0];
	blend.dstAlpha = factors.size() == 4 ? factors[3] : factors[1];
	return true;
}

/**
 * @brief Parses `sampler <filter> <wrapS> [wrapT]`.
 * @param arguments Tokens after the keyword.
 * @param sampler Receives the sampler.
 * @param problem Receives a message on failure.
 * @return True when the arguments parsed.
 *
 * One directive for the whole sampler rather than a keyword per field, because a sampler is
 * a small value and a script that states it once should state it in one line.
 */
bool samplerFrom(const std::vector<Token>& arguments, SamplerDescription& sampler,
				 std::string& problem)
{
	if (arguments.size() < 2) {
		problem = "sampler needs a filter and a wrap mode";
		return false;
	}
	if (!parseSamplerFiltering(arguments[0].text, sampler.filtering)) {
		problem = "unknown sampler filter '" + arguments[0].text + "'";
		return false;
	}
	if (!parseSamplerWrapping(arguments[1].text, sampler.wrapS)) {
		problem = "unknown wrap mode '" + arguments[1].text + "'";
		return false;
	}
	sampler.wrapT = sampler.wrapS;
	if (arguments.size() > 2 && !parseSamplerWrapping(arguments[2].text, sampler.wrapT)) {
		problem = "unknown wrap mode '" + arguments[2].text + "'";
		return false;
	}
	if (arguments.size() > 3 && !parseSamplerWrapping(arguments[3].text, sampler.wrapR)) {
		problem = "unknown wrap mode '" + arguments[3].text + "'";
		return false;
	}
	if (arguments.size() > 4 && !parseFloat(arguments[4].text, sampler.maxAnisotropy)) {
		problem = "expected a number, found '" + arguments[4].text + "'";
		return false;
	}
	if (arguments.size() > 5 && !parseFloat(arguments[5].text, sampler.lodBias)) {
		problem = "expected a number, found '" + arguments[5].text + "'";
		return false;
	}
	if (arguments.size() > 6) {
		problem = "sampler has too many arguments";
		return false;
	}
	return true;
}

/**
 * @brief Maps a legacy Quake compatibility keyword to @ref LegacySurfaceOptions.
 * @param name Keyword/parameter text.
 * @param legacy Options to set.
 * @return True when @p name was a legacy switch.
 */
bool legacyParmFromName(std::string_view name, LegacySurfaceOptions& legacy)
{
	if (Elv::Util::equalsIgnoreCaseAscii(name, "autosprite2")) {
		legacy.autoSprite2 = true;
		return true;
	}
	if (Elv::Util::equalsIgnoreCaseAscii(name, "projectionShadow")) {
		legacy.projectionShadow = true;
		return true;
	}
	if (Elv::Util::equalsIgnoreCaseAscii(name, "nomipmaps")) {
		legacy.noMipmaps = true;
		return true;
	}
	if (Elv::Util::equalsIgnoreCaseAscii(name, "nopicmip")) {
		legacy.noPicMip = true;
		return true;
	}
	if (Elv::Util::equalsIgnoreCaseAscii(name, "clampTime")) {
		legacy.clampTime = true;
		return true;
	}
	if (Elv::Util::equalsIgnoreCaseAscii(name, "entityMergable")) {
		legacy.entityMergable = true;
		return true;
	}
	return false;
}

bool parseCustomShaderDirective(CustomShaderSpec& spec, const std::vector<Token>& tokens,
								std::size_t line, const ScriptParseOptions& options,
								DiagnosticSink& sink)
{
	const std::vector<Token> arguments(tokens.begin() + 1, tokens.end());
	const auto fail = [&](std::string message) { sink.report(line, std::move(message)); };
	const auto need = [&](std::size_t count) {
		if (arguments.size() >= count)
			return true;
		fail("'" + tokens[0].text + "' needs " + std::to_string(count) + " argument(s)");
		return false;
	};

	if (matches(tokens[0], options, "shaderProgram")) {
		if (need(1))
			spec.name = arguments[0].text;
		return true;
	}
	if (matches(tokens[0], options, "vertexShader")) {
		if (need(1))
			spec.vertex = arguments[0].text;
		return true;
	}
	if (matches(tokens[0], options, "fragmentShader")) {
		if (need(1))
			spec.fragment = arguments[0].text;
		return true;
	}
	if (matches(tokens[0], options, "geometryShader")) {
		if (need(1))
			spec.geometry = arguments[0].text;
		return true;
	}
	if (matches(tokens[0], options, "tessControlShader")) {
		if (need(1))
			spec.tessControl = arguments[0].text;
		return true;
	}
	if (matches(tokens[0], options, "tessEvalShader")) {
		if (need(1))
			spec.tessEval = arguments[0].text;
		return true;
	}
	if (matches(tokens[0], options, "computeShader")) {
		if (need(1))
			spec.compute = arguments[0].text;
		return true;
	}
	if (matches(tokens[0], options, "shaderParam")) {
		if (!need(2))
			return true;
		float idxFloat = -1.0f;
		if (!parseFloat(arguments[0].text, idxFloat)) {
			fail("shaderParam index must be an integer in [0, 3]");
			return true;
		}
		const int idx = static_cast<int>(idxFloat);
		if (idx < 0 || idx > 3 || static_cast<float>(idx) != idxFloat) {
			fail("shaderParam index must be an integer in [0, 3]");
			return true;
		}
		glm::fvec4 value(0.0f);
		const std::size_t count = std::min<std::size_t>(arguments.size() - 1u, 4u);
		for (std::size_t i = 0u; i < count; ++i) {
			float component = 0.0f;
			if (!parseFloat(arguments[1u + i].text, component)) {
				fail("expected a number, found '" + arguments[1u + i].text + "'");
				return true;
			}
			value[static_cast<int>(i)] = component;
		}
		spec.params[static_cast<std::size_t>(idx)] = value;
		spec.paramMask = static_cast<std::uint8_t>(spec.paramMask | (1u << idx));
		return true;
	}
	return false;
}

/**
 * @brief Applies one surface-level directive.
 * @param script Surface being filled.
 * @param tokens Whole line, keyword first.
 * @param line One-based line number.
 * @param options Accept/diagnose policy.
 * @param sink Where problems go.
 */
void parseSurfaceDirective(SurfaceScript& script, const std::vector<Token>& tokens,
						   std::size_t line, const ScriptParseOptions& options,
						   DiagnosticSink& sink)
{
	const std::vector<Token> arguments(tokens.begin() + 1, tokens.end());
	const auto fail = [&](std::string message) { sink.report(line, std::move(message)); };
	const auto need = [&](std::size_t count) {
		if (arguments.size() >= count)
			return true;
		fail("'" + tokens[0].text + "' needs " + std::to_string(count) + " argument(s)");
		return false;
	};
	const auto number = [&](std::size_t index, float& value) {
		if (!parseFloat(arguments[index].text, value)) {
			fail("expected a number, found '" + arguments[index].text + "'");
			return false;
		}
		return true;
	};

	if (matches(tokens[0], options, "surfaceParm", "surfaceparm")) {
		if (!need(1))
			return;
		if (legacyParmFromName(arguments[0].text, script.legacy))
			return;
		SurfaceFlag flag;
		if (!parseSurfaceFlag(arguments[0].text, flag)) {
			fail("unknown surface flag '" + arguments[0].text + "'");
			return;
		}
		script.surfaceFlags |= surfaceFlag(flag);
		return;
	}
	if (matches(tokens[0], options, "cull")) {
		if (!need(1))
			return;
		Kld::CullMode mode;
		if (!parseCullMode(arguments[0].text, mode)) {
			fail("unknown cull mode '" + arguments[0].text + "'");
			return;
		}
		script.state.cull = mode;
		return;
	}
	if (matches(tokens[0], options, "depthTest")) {
		if (!need(1))
			return;
		bool enabled = false;
		if (parseBool(arguments[0].text, enabled)) {
			script.state.depth.testEnabled = enabled;
			if (!enabled && arguments.size() > 1) {
				Kld::CompareOp compare;
				if (!parseCompareOp(arguments[1].text, compare)) {
					fail("unknown depth comparison '" + arguments[1].text + "'");
					return;
				}
				script.state.depth.compare = compare;
			}
			return;
		}
		Kld::CompareOp compare;
		if (!parseCompareOp(arguments[0].text, compare)) {
			fail("unknown depth comparison '" + arguments[0].text + "'");
			return;
		}
		script.state.depth.testEnabled = true;
		script.state.depth.compare = compare;
		return;
	}
	if (matches(tokens[0], options, "depthWrite")) {
		if (!need(1))
			return;
		bool enabled = false;
		if (!parseBool(arguments[0].text, enabled)) {
			fail("expected on or off, found '" + arguments[0].text + "'");
			return;
		}
		script.state.depth.writeEnabled = enabled;
		return;
	}
	if (matches(tokens[0], options, "alphaTest", "alphaFunc")) {
		if (!need(1))
			return;
		bool enabled = false;
		if (parseBool(arguments[0].text, enabled)) {
			script.state.alphaTest.enabled = enabled;
			if (!enabled && arguments.size() > 1) {
				Kld::CompareOp compare;
				if (!parseCompareOp(arguments[1].text, compare)) {
					fail("unknown alpha comparison '" + arguments[1].text + "'");
					return;
				}
				script.state.alphaTest.compare = compare;
				if (arguments.size() > 2
					&& !number(2, script.state.alphaTest.reference))
					return;
			}
			return;
		}
		Kld::CompareOp compare;
		if (!parseCompareOp(arguments[0].text, compare)) {
			fail("unknown alpha comparison '" + arguments[0].text + "'");
			return;
		}
		script.state.alphaTest.enabled = true;
		script.state.alphaTest.compare = compare;
		if (arguments.size() > 1 && !number(1, script.state.alphaTest.reference))
			return;
		return;
	}
	if (matches(tokens[0], options, "blend", "blendfunc")) {
		std::string problem;
		BlendState blend;
		if (!blendFrom(arguments, blend, problem)) {
			fail(problem);
			return;
		}
		script.state.blend = blend;
		if (blend.enabled && script.state.queue == RenderQueue::Opaque)
			script.state.queue = RenderQueue::Transparent;
		return;
	}
	if (matches(tokens[0], options, "queue", "sort")) {
		if (arguments.empty())
			return;
		int offset = 0;
		if (parseInt(arguments[0].text, offset) && !arguments[0].quoted) {
			script.state.queueOffset = static_cast<std::int16_t>(offset);
			return;
		}
		RenderQueue queue;
		if (!parseRenderQueue(arguments[0].text, queue)) {
			fail("unknown render queue '" + arguments[0].text + "'");
			return;
		}
		script.state.queue = queue;
		if (arguments.size() > 1 && parseInt(arguments[1].text, offset))
			script.state.queueOffset = static_cast<std::int16_t>(offset);
		return;
	}
	if (matches(tokens[0], options, "polygonOffset")) {
		if (!need(2))
			return;
		script.state.polygonOffset = true;
		if (!number(0, script.state.polygonOffsetFactor) || !number(1, script.state.polygonOffsetUnits))
			return;
		return;
	}
	if (matches(tokens[0], options, "fog")) {
		if (!need(1))
			return;
		bool enabled = true;
		if (!parseBool(arguments[0].text, enabled)) {
			fail("expected on or off, found '" + arguments[0].text + "'");
			return;
		}
		script.state.fog = enabled;
		return;
	}
	if (matches(tokens[0], options, "wireframe")) {
		if (!need(1))
			return;
		bool enabled = false;
		if (!parseBool(arguments[0].text, enabled)) {
			fail("expected on or off, found '" + arguments[0].text + "'");
			return;
		}
		script.state.wireframe = enabled;
		return;
	}
	if (matches(tokens[0], options, "colourWriteMask")) {
		if (!need(1))
			return;
		int mask = 0;
		if (!parseInt(arguments[0].text, mask) || mask < 0 || mask > 0x0f) {
		fail("colourWriteMask needs an integer in [0, 15]");
			return;
		}
		script.state.colourWriteMask = static_cast<std::uint8_t>(mask);
		return;
	}
	if (matches(tokens[0], options, "editorImage", "qer_editorimage")) {
		if (!need(1))
			return;
		script.editorImage = arguments[0].text;
		return;
	}
	if (matches(tokens[0], options, "baseColour")) {
		if (!need(3))
			return;
		if (!number(0, script.baseColourFactor.r) || !number(1, script.baseColourFactor.g) ||
			!number(2, script.baseColourFactor.b))
			return;
		if (arguments.size() > 3 && !number(3, script.baseColourFactor.a))
			return;
		return;
	}
	if (matches(tokens[0], options, "opacity")) {
		if (!need(1) || !number(0, script.baseColourFactor.a))
			return;
		return;
	}
	if (matches(tokens[0], options, "metallic")) {
		if (!need(1) || !number(0, script.metallicFactor))
			return;
		return;
	}
	if (matches(tokens[0], options, "roughness")) {
		if (!need(1) || !number(0, script.roughnessFactor))
			return;
		return;
	}
	if (matches(tokens[0], options, "emissive")) {
		if (!need(3))
			return;
		if (!number(0, script.emissiveFactor.r) || !number(1, script.emissiveFactor.g) ||
			!number(2, script.emissiveFactor.b))
			return;
		if (arguments.size() > 3 && !number(3, script.emissiveStrength))
			return;
		return;
	}
	if (matches(tokens[0], options, "emissiveStrength")) {
		if (!need(1) || !number(0, script.emissiveStrength))
			return;
		return;
	}
	if (matches(tokens[0], options, "normalScale")) {
		if (!need(1) || !number(0, script.normalScale))
			return;
		return;
	}
	if (matches(tokens[0], options, "occlusionStrength")) {
		if (!need(1) || !number(0, script.occlusionStrength))
			return;
		return;
	}
	// Legacy Phong/Blinn surface fields (the Assimp border, §5.2). They are first-class model
	// fields rather than importer-only values so `.lss` and the material description carry them.
	if (matches(tokens[0], options, "ambient")) {
		if (!need(3) || !number(0, script.ambientColour.r) || !number(1, script.ambientColour.g)
			|| !number(2, script.ambientColour.b))
			return;
		return;
	}
	if (matches(tokens[0], options, "specularColour")) {
		if (!need(3) || !number(0, script.specularColour.r) || !number(1, script.specularColour.g)
			|| !number(2, script.specularColour.b))
			return;
		return;
	}
	if (matches(tokens[0], options, "transparent", "transparentColour")) {
		if (!need(3) || !number(0, script.transparentColour.r)
			|| !number(1, script.transparentColour.g)
			|| !number(2, script.transparentColour.b))
			return;
		return;
	}
	if (matches(tokens[0], options, "reflective", "reflectiveColour")) {
		if (!need(3) || !number(0, script.reflectiveColour.r)
			|| !number(1, script.reflectiveColour.g)
			|| !number(2, script.reflectiveColour.b))
			return;
		return;
	}
	if (matches(tokens[0], options, "reflectivity")) {
		if (!need(1) || !number(0, script.reflectivity))
			return;
		return;
	}
	if (matches(tokens[0], options, "shininess")) {
		if (!need(1) || !number(0, script.shininess))
			return;
		return;
	}
	if (matches(tokens[0], options, "shininessStrength")) {
		if (!need(1) || !number(0, script.shininessStrength))
			return;
		return;
	}
	if (matches(tokens[0], options, "shadingModel")) {
		if (!need(1))
			return;
		ShadingModel model;
		if (!parseShadingModel(arguments[0].text, model)) {
			fail("unknown shading model '" + arguments[0].text + "'");
			return;
		}
		script.shadingModel = model;
		return;
	}
	// The glTF extension parameters (§5.1). One directive per family, positional arguments, and
	// only the ones the extension actually has - a script that says nothing about clearcoat writes
	// a material without one, exactly like an asset that never mentioned it.
	if (matches(tokens[0], options, "clearcoat")) {
		if (!need(1) || !number(0, script.clearcoatFactor))
			return;
		if (arguments.size() > 1 && !number(1, script.clearcoatRoughness))
			return;
		if (arguments.size() > 2 && !number(2, script.clearcoatNormalScale))
			return;
		return;
	}
	if (matches(tokens[0], options, "sheen")) {
		if (!need(3))
			return;
		if (!number(0, script.sheenColourFactor.r) ||
			!number(1, script.sheenColourFactor.g) ||
			!number(2, script.sheenColourFactor.b))
			return;
		if (arguments.size() > 3 && !number(3, script.sheenRoughness))
			return;
		return;
	}
	if (matches(tokens[0], options, "transmission")) {
		if (!need(1) || !number(0, script.transmissionFactor))
			return;
		return;
	}
	if (matches(tokens[0], options, "volume")) {
		if (!need(1) || !number(0, script.thicknessFactor))
			return;
		if (arguments.size() > 1) {
			if (Elv::Util::equalsIgnoreCaseAscii(arguments[1].text, "inf")
				|| Elv::Util::equalsIgnoreCaseAscii(arguments[1].text, "infinity")) {
				script.attenuationDistance = std::numeric_limits<float>::infinity();
			} else if (!number(1, script.attenuationDistance)) {
				return;
			}
		}
		if (arguments.size() > 4) {
			if (!number(2, script.attenuationColour.r) ||
				!number(3, script.attenuationColour.g) ||
				!number(4, script.attenuationColour.b))
				return;
		}
		return;
	}
	if (matches(tokens[0], options, "ior")) {
		if (!need(1) || !number(0, script.ior))
			return;
		return;
	}
	if (matches(tokens[0], options, "iridescence")) {
		if (!need(1) || !number(0, script.iridescenceFactor))
			return;
		if (arguments.size() > 1 && !number(1, script.iridescenceIor))
			return;
		if (arguments.size() > 2 && !number(2, script.iridescenceThicknessMinimum))
			return;
		if (arguments.size() > 3 && !number(3, script.iridescenceThicknessMaximum))
			return;
		return;
	}
	if (matches(tokens[0], options, "anisotropy")) {
		if (!need(1) || !number(0, script.anisotropyStrength))
			return;
		if (arguments.size() > 1 && !number(1, script.anisotropyRotation))
			return;
		return;
	}
	if (matches(tokens[0], options, "dispersion")) {
		if (!need(1) || !number(0, script.dispersion))
			return;
		return;
	}
	// The refraction tier (§5.6): where the transmitted radiance comes from and what `volume`'s
	// thickness means. The names are `refractionModeName`/`refractionTypeName`'s.
	if (matches(tokens[0], options, "refractionMode")) {
		if (!need(1))
			return;
		RefractionMode mode;
		if (!parseRefractionMode(arguments[0].text, mode)) {
			fail("unknown refraction mode '" + arguments[0].text + "'");
			return;
		}
		script.refractionMode = mode;
		return;
	}
	if (matches(tokens[0], options, "refractionType")) {
		if (!need(1))
			return;
		RefractionType type;
		if (!parseRefractionType(arguments[0].text, type)) {
			fail("unknown refraction type '" + arguments[0].text + "'");
			return;
		}
		script.refractionType = type;
		return;
	}
	if (matches(tokens[0], options, "specular")) {
		if (!need(1) || !number(0, script.specularFactor))
			return;
		if (arguments.size() > 3) {
			if (!number(1, script.specularColourFactor.r) ||
				!number(2, script.specularColourFactor.g) ||
				!number(3, script.specularColourFactor.b))
				return;
		}
		return;
	}
	if (matches(tokens[0], options, "parallax")) {
		if (!need(1) || !number(0, script.heightScale))
			return;
		for (std::size_t index = 1; index < arguments.size(); ++index) {
			const std::string& token = arguments[index].text;
			if (Elv::Util::equalsIgnoreCaseAscii(token, "silhouette")) {
				script.parallaxSilhouetteClip = true;
			} else if (Elv::Util::equalsIgnoreCaseAscii(token, "curved")) {
				script.parallaxCurvedHorizon = true;
			} else if (Elv::Util::equalsIgnoreCaseAscii(token, "selfShadow")) {
				if (++index >= arguments.size() || !number(index, script.parallaxSelfShadow))
					return;
			} else if (Elv::Util::equalsIgnoreCaseAscii(token, "steps")) {
				float steps = float(script.parallaxSteps);
				if (++index >= arguments.size() || !number(index, steps))
					return;
				script.parallaxSteps = std::clamp<std::uint32_t>(
					static_cast<std::uint32_t>(std::max(steps, 1.0f)), 1u, 64u);
			} else if (Elv::Util::equalsIgnoreCaseAscii(token, "curvature")) {
				if (index + 2 >= arguments.size()
					|| !number(++index, script.parallaxCurvature.x)
					|| !number(++index, script.parallaxCurvature.y))
					return;
			} else {
				fail("unknown parallax option '" + token + "'");
				return;
			}
		}
		return;
	}
	if (matches(tokens[0], options, "detail")) {
		// `detail "<texture>" <scale> [<strength>]`: the detail layer's tiling multiplier and
		// strength. The texture goes into the named slot so a `textureSlot detail` block can still
		// carry a sampler, uvTransform or texCoord for the detail UVs.
		if (!need(2))
			return;
		float scale = script.detailScale;
		if (!number(1, scale))
			return;
		if (scale <= 0.0f) {
			fail("detail scale must be positive");
			return;
		}
		float strength = script.detailStrength;
		if (arguments.size() >= 3 && !number(2, strength))
			return;
		DetailQuality quality = script.detailQuality;
		if (arguments.size() >= 4 && !parseDetailQuality(arguments[3].text, quality)) {
			fail("unknown detail quality '" + arguments[3].text + "'");
			return;
		}
		script.textures[static_cast<std::size_t>(TextureSlot::Detail)].texture =
			script.addTexturePath(arguments[0].text);
		script.detailScale = scale;
		script.detailStrength = std::clamp(strength, 0.0f, 1.0f);
		script.detailQuality = quality;
		return;
	}
	if (matches(tokens[0], options, "detailNormal")) {
		// `detailNormal "<texture>" [<strength> [<udn|reoriented>]]`: the tiling detail normal map
		// and how far it tilts the shading normal. It shares the detail layer's UV row, tiling
		// scale and sampled unit (the 32-unit table is full, TEXTURE_SLOTS.md §1), so the texture
		// goes into its own slot and a `textureSlot detailNormal` block can carry its sampler.
		if (!need(1))
			return;
		float strength = script.detailNormalStrength > 0.0f ? script.detailNormalStrength : 1.0f;
		if (arguments.size() >= 2 && !number(1, strength))
			return;
		DetailNormalBlend blend = script.detailNormalBlend;
		if (arguments.size() >= 3 && !parseDetailNormalBlend(arguments[2].text, blend)) {
			fail("unknown detail normal blend '" + arguments[2].text + "'");
			return;
		}
		script.textures[static_cast<std::size_t>(TextureSlot::DetailNormal)].texture =
			script.addTexturePath(arguments[0].text);
		script.detailNormalStrength = std::clamp(strength, 0.0f, 1.0f);
		script.detailNormalBlend = blend;
		return;
	}
	if (matches(tokens[0], options, "macro")) {
		if (!need(2))
			return;
		float scale = script.macroScale;
		if (!number(1, scale))
			return;
		if (scale <= 0.0f) {
			fail("macro scale must be positive");
			return;
		}
		float strength = script.macroStrength;
		if (arguments.size() >= 3 && !number(2, strength))
			return;
		script.textures[static_cast<std::size_t>(TextureSlot::Macro)].texture =
			script.addTexturePath(arguments[0].text);
		script.macroScale = scale;
		script.macroStrength = std::clamp(strength, 0.0f, 1.0f);
		return;
	}
	if (matches(tokens[0], options, "scatter")) {
		if (!need(1) || !number(0, script.scatterStrength))
			return;
		if (arguments.size() > 3) {
			if (!number(1, script.multiscatterColourFactor.r)
				|| !number(2, script.multiscatterColourFactor.g)
				|| !number(3, script.multiscatterColourFactor.b))
				return;
		}
		if (arguments.size() > 4 && !number(4, script.scatterAnisotropy))
			return;
		return;
	}
	if (matches(tokens[0], options, "sampler")) {
		std::string problem;
		SamplerDescription sampler;
		if (!samplerFrom(arguments, sampler, problem)) {
			fail(problem);
			return;
		}
		script.sampler = sampler;
		return;
	}
	if (parseCustomShaderDirective(script.customShader, tokens, line, options, sink))
		return;
	if (matches(tokens[0], options, "stage")) {
		fail("'stage' must be followed by a block on the next line");
		return;
	}
	if (legacyParmFromName(tokens[0].text, script.legacy))
		return;
	if (matches(tokens[0], options, "tesssize")) {
		if (!need(1))
			return;
		float size = 0.0f;
		if (!number(0, size))
			return;
		if (!(size > 0.0f)) {
			fail("tesssize must be positive");
			return;
		}
		script.legacy.tessSize = static_cast<std::uint32_t>(size + 0.5f);
		return;
	}
	sink.report(line, "unknown directive '" + tokens[0].text + "'");
}

/**
 * @brief Applies one stage-level directive.
 * @param script Surface the stage belongs to (texture name table lives there).
 * @param stage Stage being filled.
 * @param tokens Whole line, keyword first.
 * @param line One-based line number.
 * @param options Accept/diagnose policy.
 * @param sink Where problems go.
 */
void parseTextureSlotDirective(SurfaceScript& script, TextureBinding& binding,
							   const std::vector<Token>& tokens, std::size_t line,
							   const ScriptParseOptions& options, DiagnosticSink& sink);

void parseStageDirective(SurfaceScript& script, MaterialStage& stage,
						 const std::vector<Token>& tokens, std::size_t line,
						 const ScriptParseOptions& options, DiagnosticSink& sink)
{
	const std::vector<Token> arguments(tokens.begin() + 1, tokens.end());
	const auto fail = [&](std::string message) { sink.report(line, std::move(message)); };
	const auto need = [&](std::size_t count) {
		if (arguments.size() >= count)
			return true;
		fail("'" + tokens[0].text + "' needs " + std::to_string(count) + " argument(s)");
		return false;
	};

	if (matches(tokens[0], options, "texture", "map")
		|| matches(tokens[0], options, "texture", "clampmap")) {
		if (!need(1))
			return;
		stage.texture.texture = script.addTexturePath(arguments[0].text);
		return;
	}
	if (matches(tokens[0], options, "sampler")) {
		std::string problem;
		SamplerDescription sampler;
		if (!samplerFrom(arguments, sampler, problem)) {
			fail(problem);
			return;
		}
		stage.texture.sampler = sampler;
		return;
	}
	if (matches(tokens[0], options, "texCoord")
		|| matches(tokens[0], options, "uvTransform")
		|| matches(tokens[0], options, "factor") || matches(tokens[0], options, "textureBlend")
		|| matches(tokens[0], options, "texBlend") || matches(tokens[0], options, "textureOp")
		|| matches(tokens[0], options, "texOp") || matches(tokens[0], options, "textureMapping")
		|| matches(tokens[0], options, "texMapping") || matches(tokens[0], options, "mapping")
		|| matches(tokens[0], options, "mappingAxis") || matches(tokens[0], options, "texMapAxis")
		|| matches(tokens[0], options, "texFlags") || matches(tokens[0], options, "textureFlags")
		|| matches(tokens[0], options, "stack")) {
		parseTextureSlotDirective(script, stage.texture, tokens, line, options, sink);
		return;
	}
	if (matches(tokens[0], options, "textureAnimation", "animMap")) {
		if (!need(2))
			return;
		const bool framesFirst = parseFloat(arguments[0].text, stage.animationFps);
		const std::size_t last = arguments.size() - 1;
		if (!framesFirst && !parseFloat(arguments[last].text, stage.animationFps)) {
			fail("textureAnimation needs a frame rate");
			return;
		}
		const std::size_t first = framesFirst ? 1 : 0;
		const std::size_t end = framesFirst ? arguments.size() : last;
		for (std::size_t index = first; index < end; ++index)
			stage.animationFrames.push_back(script.addTexturePath(arguments[index].text));
		return;
	}
	if (matches(tokens[0], options, "blend", "blendfunc")) {
		std::string problem;
		BlendState blend;
		if (!blendFrom(arguments, blend, problem)) {
			fail(problem);
			return;
		}
		stage.blend = blend;
		return;
	}
	if (matches(tokens[0], options, "depthWrite")) {
		if (!need(1))
			return;
		bool enabled = false;
		if (!parseBool(arguments[0].text, enabled)) {
			fail("expected on or off, found '" + arguments[0].text + "'");
			return;
		}
		stage.depthWrite = enabled;
		return;
	}
	if (matches(tokens[0], options, "uvSource", "tcGen")) {
		if (!need(1))
			return;
		UvSource source;
		if (!parseUvSource(arguments[0].text, source)) {
			fail("unknown UV source '" + arguments[0].text + "'");
			return;
		}
		stage.uvSource = source;
		return;
	}
	if (matches(tokens[0], options, "uvMod", "tcMod")) {
		if (!need(1))
			return;
		UvModifier modifier;
		if (!parseUvModifierKind(arguments[0].text, modifier.kind)) {
			fail("unknown UV modifier '" + arguments[0].text + "'");
			return;
		}
		float first = 0.0f;
		float second = 0.0f;
		float third = 0.0f;
		switch (modifier.kind) {
		case UvModifierKind::Scroll:
			if (!need(3) || !parseFloat(arguments[1].text, modifier.scroll.x)
				|| !parseFloat(arguments[2].text, modifier.scroll.y))
				return;
			break;
		case UvModifierKind::Scale:
			if (!need(3) || !parseFloat(arguments[1].text, modifier.scale.x)
				|| !parseFloat(arguments[2].text, modifier.scale.y))
				return;
			break;
		case UvModifierKind::Rotate:
			if (!need(2) || !parseFloat(arguments[1].text, modifier.rotateSpeed))
				return;
			break;
		case UvModifierKind::Stretch:
			if (!need(2) || !parseFloat(arguments[1].text, modifier.stretch))
				return;
			if (arguments.size() > 2) {
				std::string problem;
				if (!waveformFrom(arguments, 2, modifier.wave, problem)) {
					fail(problem);
					return;
				}
			}
			break;
		case UvModifierKind::Turbulent:
			if (!need(4) || !parseFloat(arguments[1].text, first)
				|| !parseFloat(arguments[2].text, second)
				|| !parseFloat(arguments[3].text, third))
				return;
			modifier.turbulenceScale = first;
			break;
		}
		stage.uvModifiers.push_back(modifier);
		return;
	}
	if (matches(tokens[0], options, "colourGen", "rgbGen")) {
		if (!need(1))
			return;
		ColourSource source;
		if (!parseColourSource(arguments[0].text, source)) {
			fail("unknown colour source '" + arguments[0].text + "'");
			return;
		}
		stage.colour.source = source;
		std::string problem;
		if (source == ColourSource::Wave) {
			if (!waveformFrom(arguments, 1, stage.colour.wave, problem))
				fail(problem);
			return;
		}
		if (source == ColourSource::Exact) {
			if (!need(4) || !parseFloat(arguments[1].text, stage.colour.exact.r)
				|| !parseFloat(arguments[2].text, stage.colour.exact.g)
				|| !parseFloat(arguments[3].text, stage.colour.exact.b)) {
				fail("'colourGen exact' needs three colour components");
				return;
			}
		}
		return;
	}
	if (matches(tokens[0], options, "alphaGen")) {
		if (!need(1))
			return;
		AlphaSource source;
		if (!parseAlphaSource(arguments[0].text, source)) {
			fail("unknown alpha source '" + arguments[0].text + "'");
			return;
		}
		stage.alpha.source = source;
		std::string problem;
		if (source == AlphaSource::Wave) {
			if (!waveformFrom(arguments, 1, stage.alpha.wave, problem))
				fail(problem);
			return;
		}
		if (source == AlphaSource::Constant) {
			if (!need(2) || !parseFloat(arguments[1].text, stage.alpha.constant)) {
				fail("'alphaGen constant' needs one alpha value");
				return;
			}
		}
		return;
	}
	if (matches(tokens[0], options, "deform", "deformVertexes")) {
		if (!need(1))
			return;
		Deform deform;
		if (!parseDeformKind(arguments[0].text, deform.kind)) {
			fail("unknown deformation '" + arguments[0].text + "'");
			return;
		}
		std::string problem;
		switch (deform.kind) {
		case DeformKind::Wave:
		case DeformKind::Normal:
			if (!need(2) || !parseFloat(arguments[1].text, deform.spread)) {
				fail("a waveform deformation needs a spread");
				return;
			}
			if (!waveformFrom(arguments, 2, deform.wave, problem)) {
				fail(problem);
				return;
			}
			break;
		case DeformKind::Bulge:
			if (!need(2) || !parseFloat(arguments[1].text, deform.spread)) {
				fail("a bulge deformation needs a spread");
				return;
			}
			break;
		case DeformKind::Move:
			if (!need(4) || !parseFloat(arguments[1].text, deform.move.x)
				|| !parseFloat(arguments[2].text, deform.move.y)
				|| !parseFloat(arguments[3].text, deform.move.z)) {
				fail("'deform move' needs three direction components");
				return;
			}
			if (arguments.size() > 4 && !waveformFrom(arguments, 4, deform.wave, problem)) {
				fail(problem);
				return;
			}
			break;
		case DeformKind::AutoSprite:
			break;
		}
		stage.deforms.push_back(deform);
		return;
	}
	if (parseCustomShaderDirective(stage.customShader, tokens, line, options, sink))
		return;
	if (matches(tokens[0], options, "stage")) {
		fail("a stage cannot contain another stage");
		return;
	}
	// Stage-scope legacy switches are normalised onto the surface's legacy block.
	if (legacyParmFromName(tokens[0].text, script.legacy))
		return;
	sink.report(line, "unknown stage directive '" + tokens[0].text + "'");
}

/**
 * @brief Applies one named-slot texture directive.
 * @param script Surface that owns the path table.
 * @param binding Binding being filled.
 * @param tokens Whole line, keyword first.
 * @param line One-based line number.
 * @param options Accept/diagnose policy.
 * @param sink Where problems go.
 */
void parseTextureSlotDirective(SurfaceScript& script, TextureBinding& binding,
							   const std::vector<Token>& tokens, std::size_t line,
							   const ScriptParseOptions& options, DiagnosticSink& sink)
{
	const std::vector<Token> arguments(tokens.begin() + 1, tokens.end());
	const auto fail = [&](std::string message) { sink.report(line, std::move(message)); };
	const auto need = [&](std::size_t count) {
		if (arguments.size() >= count)
			return true;
		fail("'" + tokens[0].text + "' needs " + std::to_string(count) + " argument(s)");
		return false;
	};
	const auto number = [&](std::size_t index, float& value) {
		if (!parseFloat(arguments[index].text, value)) {
			fail("expected a number, found '" + arguments[index].text + "'");
			return false;
		}
		return true;
	};
	if (matches(tokens[0], options, "texture", "map")
		|| matches(tokens[0], options, "texture", "clampmap")) {
		if (!need(1))
			return;
		binding.texture = script.addTexturePath(arguments[0].text);
		return;
	}
	if (matches(tokens[0], options, "sampler")) {
		std::string problem;
		SamplerDescription sampler;
		if (!samplerFrom(arguments, sampler, problem)) {
			fail(problem);
			return;
		}
		binding.sampler = sampler;
		return;
	}
	if (matches(tokens[0], options, "texCoord")) {
		if (!need(1))
			return;
		int value = 0;
		if (!parseInt(arguments[0].text, value) || value < 0) {
			fail("texCoord needs a non-negative integer");
			return;
		}
		binding.texCoord = static_cast<std::uint32_t>(value);
		return;
	}
	if (matches(tokens[0], options, "uvTransform")) {
		if (!need(5))
			return;
		if (!number(0, binding.transform.offset.x) || !number(1, binding.transform.offset.y)
			|| !number(2, binding.transform.scale.x) || !number(3, binding.transform.scale.y)
			|| !number(4, binding.transform.rotation))
			return;
		binding.transform.enabled = true;
		return;
	}
	if (matches(tokens[0], options, "factor") || matches(tokens[0], options, "textureBlend") || matches(tokens[0], options, "texBlend")) {
		if (!need(1) || !number(0, binding.factor))
			return;
		return;
	}
	if (matches(tokens[0], options, "textureOp") || matches(tokens[0], options, "texOp")) {
		if (!need(1))
			return;
		TextureOp op;
		if (!parseTextureOp(arguments[0].text, op)) {
			fail("unknown texture operation '" + arguments[0].text + "'");
			return;
		}
		binding.op = op;
		return;
	}
	if (matches(tokens[0], options, "textureMapping") || matches(tokens[0], options, "texMapping") || matches(tokens[0], options, "mapping")) {
		if (!need(1))
			return;
		TextureMapping mapping;
		if (!parseTextureMapping(arguments[0].text, mapping)) {
			fail("unknown texture mapping '" + arguments[0].text + "'");
			return;
		}
		binding.mapping = mapping;
		return;
	}
	if (matches(tokens[0], options, "mappingAxis") || matches(tokens[0], options, "texMapAxis")) {
		if (!need(3) || !number(0, binding.mappingAxis.x)
			|| !number(1, binding.mappingAxis.y) || !number(2, binding.mappingAxis.z))
			return;
		return;
	}
	if (matches(tokens[0], options, "texFlags") || matches(tokens[0], options, "textureFlags")) {
		if (!need(1))
			return;
		for (const Token& argument : arguments) {
			TextureFlag flag;
			if (!parseTextureFlag(argument.text, flag)) {
				fail("unknown texture flag '" + argument.text + "'");
				return;
			}
			binding.flags |= textureFlag(flag);
		}
		return;
	}
	if (matches(tokens[0], options, "stack")) {
		if (!need(1))
			return;
		int value = 0;
		if (!parseInt(arguments[0].text, value) || value < 0) {
			fail("stack needs a non-negative integer");
			return;
		}
		binding.stack = static_cast<std::uint32_t>(value);
		return;
	}
	sink.report(line, "unknown texture slot directive '" + tokens[0].text + "'");
}

/**
 * @brief One scope of the block structure.
 *
 * `{`/`}` are the only structural tokens, so a three-case enum is the whole grammar.
 */
enum class Scope : std::uint8_t {
	Top,          ///< Between surfaces.
	Surface,      ///< Inside a surface block.
	Stage,        ///< Inside a stage block.
	TextureSlot,  ///< Inside a named texture-slot block.
	TextureLayer  ///< Inside an additional texture-stack layer block.
};

} // namespace

std::uint32_t SurfaceScript::addTexturePath(std::string_view path)
{
	const std::uint32_t existing = findTexturePath(path);
	if (existing != NoIndex)
		return existing;
	texturePaths.emplace_back(path);
	return static_cast<std::uint32_t>(texturePaths.size() - 1);
}

std::uint32_t SurfaceScript::findTexturePath(std::string_view path) const
{
	for (std::size_t index = 0; index < texturePaths.size(); ++index) {
		if (texturePaths[index] == path)
			return static_cast<std::uint32_t>(index);
	}
	return NoIndex;
}

/**
 * @brief Rebuilds a parsed surface's texture table in the canonical writer order.
 *
 * The parser discovers paths in source order while the canonical writer emits bindings in
 * slot order, then layers, then stages. Rebuilding the table in that order after parsing
 * keeps `parse(write(parse(text)))` equal to `parse(text)`, including path indices; comments
 * and non-canonical directive order are intentionally normalised away.
 */
void normalizeTexturePaths(SurfaceScript& script)
{
	const std::vector<std::string> oldPaths = script.texturePaths;
	std::vector<std::string> paths;
	const auto remap = [&](std::uint32_t& index) {
		if (index == NoIndex)
			return;
		if (index >= oldPaths.size()) {
			index = NoIndex;
			return;
		}
		const std::string& path = oldPaths[index];
		for (std::size_t existing = 0; existing < paths.size(); ++existing) {
			if (paths[existing] == path) {
				index = static_cast<std::uint32_t>(existing);
				return;
			}
		}
		paths.push_back(path);
		index = static_cast<std::uint32_t>(paths.size() - 1);
	};
	for (TextureBinding& binding : script.textures) {
		if (binding.isBound())
			remap(binding.texture);
	}
	for (TextureLayer& layer : script.textureLayers) {
		if (layer.binding.isBound())
			remap(layer.binding.texture);
	}
	for (MaterialStage& stage : script.stages) {
		if (stage.texture.texture != NoIndex)
			remap(stage.texture.texture);
		for (std::uint32_t& frame : stage.animationFrames)
			remap(frame);
	}
	script.texturePaths = std::move(paths);
}

ScriptParser::ScriptParser(ScriptParseOptions parseOptions)
	: options(parseOptions)
{
}

bool ScriptParser::parse(std::istream& input, std::vector<SurfaceScript>& surfaces)
{
	messages.clear();
	DiagnosticSink sink { messages };
	const std::size_t firstSurface = surfaces.size();

	Scope scope = Scope::Top;
	std::uint32_t currentSurface = NoIndex;
	std::uint32_t currentStage = NoIndex;
	std::uint32_t currentSlot = NoIndex;
	std::uint32_t currentLayer = NoIndex;

	/// A block keyword seen on its own line, waiting for the `{` on the next one.
	enum class Pending : std::uint8_t { None, Surface, Stage, TextureSlot, TextureLayer };
	Pending pending = Pending::None;
	std::string pendingName;
	std::uint32_t pendingStack = 0;
	bool pendingIsLayer = false;
	std::size_t pendingLine = 0;

	const auto openSurface = [&](std::string name, std::size_t atLine) {
		surfaces.push_back(SurfaceScript {});
		surfaces.back().name = std::move(name);
		currentSurface = static_cast<std::uint32_t>(surfaces.size() - 1);
		currentStage = NoIndex;
		scope = Scope::Surface;
		if (surfaces.back().name.empty())
			sink.report(atLine, "a surface needs a name");
	};
	const auto openStage = [&](std::size_t atLine) {
		if (scope != Scope::Surface) {
			sink.report(atLine, "a stage may only appear inside a surface");
			return;
		}
		surfaces[currentSurface].stages.emplace_back();
		currentStage = static_cast<std::uint32_t>(surfaces[currentSurface].stages.size() - 1);
		scope = Scope::Stage;
	};
	const auto openSlot = [&](const std::string& slotName, bool isLayer, std::uint32_t stack,
							  std::size_t atLine) {
		if (scope != Scope::Surface) {
			sink.report(atLine, "a textureSlot may only appear inside a surface");
			return;
		}
		TextureSlot slot {};
		currentSlot = NoIndex;
		currentLayer = NoIndex;
		if (!parseTextureSlot(slotName, slot)) {
			sink.report(atLine, "unknown texture slot '" + slotName + "'");
			scope = isLayer ? Scope::TextureLayer : Scope::TextureSlot;
			return;
		}
		currentSlot = static_cast<std::uint32_t>(slot);
		if (isLayer) {
			SurfaceScript& surface = surfaces[currentSurface];
			TextureLayer layer;
			layer.slot = slot;
			layer.binding.stack = stack;
			surface.textureLayers.push_back(layer);
			currentLayer = static_cast<std::uint32_t>(surface.textureLayers.size() - 1);
			scope = Scope::TextureLayer;
		} else {
			scope = Scope::TextureSlot;
		}
	};

	std::string raw;
	std::size_t line = 0;
	while (std::getline(input, raw)) {
		++line;
		std::vector<Token> tokens = tokenize(raw);
		if (tokens.empty())
			continue;

		if (pending != Pending::None) {
			if (tokens.size() == 1 && tokens[0].text == "{") {
				if (pending == Pending::Surface)
					openSurface(std::move(pendingName), pendingLine);
				else if (pending == Pending::Stage)
					openStage(pendingLine);
				else
					openSlot(pendingName, pendingIsLayer, pendingStack, pendingLine);
				pending = Pending::None;
				pendingName.clear();
				pendingStack = 0;
				pendingIsLayer = false;
				continue;
			}
			sink.report(pendingLine, "'" + pendingName + "' must be followed by '{'");
			pending = Pending::None;
			pendingName.clear();
			pendingStack = 0;
			pendingIsLayer = false;
		}

		if (tokens.size() == 1 && tokens[0].text == "}") {
			if (scope == Scope::Stage) {
				scope = Scope::Surface;
				currentStage = NoIndex;
			} else if (scope == Scope::TextureSlot || scope == Scope::TextureLayer) {
				scope = Scope::Surface;
				currentSlot = NoIndex;
				currentLayer = NoIndex;
			} else if (scope == Scope::Surface) {
				scope = Scope::Top;
				currentSurface = NoIndex;
			} else {
				sink.report(line, "unexpected '}'");
			}
			continue;
		}

		if (tokens.back().text == "{") {
			tokens.pop_back();
			if (tokens.empty()) {
				if (scope == Scope::Surface)
					openStage(line);
				else if (scope == Scope::Top)
					sink.report(line, "'{' without a surface name");
				else
					sink.report(line, "unexpected '{' inside a stage");
				continue;
			}
			if (scope == Scope::Top) {
				openSurface(tokens[0].text, line);
			} else if (scope == Scope::Surface && tokens.size() == 1
					   && matches(tokens[0], options, "stage")) {
				openStage(line);
			} else if (scope == Scope::Surface && tokens.size() == 2
					   && matches(tokens[0], options, "textureSlot")) {
				openSlot(tokens[1].text, false, 0, line);
			} else if (scope == Scope::Surface && tokens.size() == 3
					   && matches(tokens[0], options, "textureLayer")) {
				int stack = 0;
				if (!parseInt(tokens[2].text, stack) || stack < 0) {
					sink.report(line, "textureLayer needs a non-negative stack index");
				} else {
					openSlot(tokens[1].text, true, static_cast<std::uint32_t>(stack), line);
				}
			} else {
				sink.report(line, "unexpected block opener '" + tokens[0].text + "'");
			}
			continue;
		}

		if (scope == Scope::Surface && tokens.size() == 2
			&& matches(tokens[0], options, "textureSlot")) {
			pending = Pending::TextureSlot;
			pendingName = tokens[1].text;
			pendingIsLayer = false;
			pendingStack = 0;
			pendingLine = line;
			continue;
		}
		if (scope == Scope::Surface && tokens.size() == 3
			&& matches(tokens[0], options, "textureLayer")) {
			int stack = 0;
			if (!parseInt(tokens[2].text, stack) || stack < 0) {
				sink.report(line, "textureLayer needs a non-negative stack index");
				continue;
			}
			pending = Pending::TextureLayer;
			pendingName = tokens[1].text;
			pendingIsLayer = true;
			pendingStack = static_cast<std::uint32_t>(stack);
			pendingLine = line;
			continue;
		}
		if (tokens.size() == 1 && scope != Scope::Stage) {
			if (scope == Scope::Top) {
				pending = Pending::Surface;
				pendingName = tokens[0].text;
				pendingLine = line;
				continue;
			}
			if (matches(tokens[0], options, "stage")) {
				pending = Pending::Stage;
				pendingName = tokens[0].text;
				pendingLine = line;
				continue;
			}
			if (scope == Scope::Surface && matches(tokens[0], options, "textureSlot")) {
				sink.report(line, "textureSlot needs a slot name");
				continue;
			}
		}

		switch (scope) {
		case Scope::Top:
			sink.report(line, "expected a surface name, found '" + tokens[0].text + "'");
			break;
		case Scope::Surface:
			parseSurfaceDirective(surfaces[currentSurface], tokens, line, options, sink);
			break;
		case Scope::Stage:
			parseStageDirective(surfaces[currentSurface],
								surfaces[currentSurface].stages[currentStage], tokens, line,
								options, sink);
			break;
		case Scope::TextureSlot:
		case Scope::TextureLayer: {
			TextureBinding ignored;
			TextureBinding* target = &ignored;
			SurfaceScript& surface = surfaces[currentSurface];
			if (scope == Scope::TextureLayer) {
				if (currentLayer != NoIndex && currentLayer < surface.textureLayers.size())
					target = &surface.textureLayers[currentLayer].binding;
			} else if (currentSlot != NoIndex) {
				target = &surface.textures[currentSlot];
			}
			parseTextureSlotDirective(surface, *target, tokens, line, options, sink);
			break;
		}
		}

		if (options.strict && !messages.empty())
			return false;
	}

	if (pending == Pending::Surface || pending == Pending::Stage)
		sink.report(pendingLine, "'" + pendingName + "' must be followed by '{'");
	if (scope != Scope::Top)
		sink.report(line, "unclosed block at the end of the file");
	for (std::size_t index = firstSurface; index < surfaces.size(); ++index)
		normalizeTexturePaths(surfaces[index]);
	return messages.empty();
}

bool parseSurfaceScripts(std::istream& input, std::vector<SurfaceScript>& surfaces,
						 std::vector<ScriptDiagnostic>* diagnostics, ScriptParseOptions options)
{
	ScriptParser parser(options);
	const bool ok = parser.parse(input, surfaces);
	if (diagnostics)
		*diagnostics = parser.diagnostics();
	return ok;
}

const SurfaceScript* findSurfaceScript(std::span<const SurfaceScript> scripts,
									  std::string_view name)
{
	for (const SurfaceScript& script : scripts) {
		if (script.name == name)
			return &script;
	}
	return nullptr;
}

SurfaceScript resolveTexturePaths(const SurfaceScript& script,
								  const std::function<std::uint32_t(std::string_view)>& lookup)
{
	SurfaceScript resolved = script;
	const auto resolve = [&](std::uint32_t& index) {
		if (index == NoIndex || index >= script.texturePaths.size())
			index = NoIndex;
		else
			index = lookup(script.texturePaths[index]);
	};
	for (TextureBinding& binding : resolved.textures)
		resolve(binding.texture);
	for (TextureLayer& layer : resolved.textureLayers)
		resolve(layer.binding.texture);
	for (MaterialStage& stage : resolved.stages) {
		resolve(stage.texture.texture);
		for (std::uint32_t& frame : stage.animationFrames)
			resolve(frame);
		stage.animationFrames.erase(
			std::remove(stage.animationFrames.begin(), stage.animationFrames.end(), NoIndex),
			stage.animationFrames.end());
	}
	return resolved;
}

MaterialDescription toMaterial(const SurfaceScript& script, std::uint32_t scriptIndex)
{
	MaterialDescription material;
	material.name = script.name;
	material.surfaceFlags = script.surfaceFlags;
	material.legacy = script.legacy;
	material.script = scriptIndex;
	material.unlit = hasSurfaceFlag(script.surfaceFlags, SurfaceFlag::NoLighting);

	AlphaMode mode = AlphaMode::Opaque;
	if (script.state.blend.enabled)
		mode = AlphaMode::Blend;
	else if (script.state.alphaTest.enabled)
		mode = AlphaMode::Mask;
	else if (hasSurfaceFlag(script.surfaceFlags, SurfaceFlag::Trans))
		mode = AlphaMode::Blend;

	material.alphaMode = mode;
	material.doubleSided = script.state.cull == Kld::CullMode::NoCulling;
	material.alphaCutoff = script.state.alphaTest.reference;
	// A script describes a legacy surface rather than a metal-rough material, so the PBR
	// factors stay at "dielectric, fully rough" unless a script says otherwise. That is also what
	// makes an imported Quake surface look like painted stone rather than polished chrome.
	material.baseColourFactor = script.baseColourFactor;
	material.metallicFactor = script.metallicFactor;
	material.roughnessFactor = script.roughnessFactor;
	material.emissiveFactor = script.emissiveFactor;
	material.emissiveStrength = script.emissiveStrength;
	material.normalScale = script.normalScale;
	material.occlusionStrength = script.occlusionStrength;
	material.samplerOverride = script.sampler;
	material.state = script.state;
	// The extension parameters travel with the material, because they are part of the description
	// rather than a per-stage decoration (§5.1).
	material.clearcoatFactor = script.clearcoatFactor;
material.clearcoatRoughness = script.clearcoatRoughness;
material.clearcoatNormalScale = script.clearcoatNormalScale;
material.sheenColourFactor = script.sheenColourFactor;
material.sheenRoughness = script.sheenRoughness;
material.transmissionFactor = script.transmissionFactor;
material.thicknessFactor = script.thicknessFactor;
material.attenuationDistance = script.attenuationDistance;
material.attenuationColour = script.attenuationColour;
material.ior = script.ior;
material.iridescenceFactor = script.iridescenceFactor;
material.iridescenceIor = script.iridescenceIor;
material.iridescenceThicknessMinimum = script.iridescenceThicknessMinimum;
material.iridescenceThicknessMaximum = script.iridescenceThicknessMaximum;
material.anisotropyStrength = script.anisotropyStrength;
material.anisotropyRotation = script.anisotropyRotation;
material.dispersion = script.dispersion;
material.refractionMode = script.refractionMode;
material.refractionType = script.refractionType;
material.specularFactor = script.specularFactor;
material.specularColourFactor = script.specularColourFactor;
material.scatterStrength = script.scatterStrength;
material.multiscatterColourFactor = script.multiscatterColourFactor;
material.scatterAnisotropy = script.scatterAnisotropy;
	material.heightScale = script.heightScale;
	material.parallaxSilhouetteClip = script.parallaxSilhouetteClip;
	material.parallaxCurvedHorizon = script.parallaxCurvedHorizon;
	material.parallaxCurvature = script.parallaxCurvature;
	material.parallaxSelfShadow = script.parallaxSelfShadow;
	material.parallaxSteps = script.parallaxSteps;
	material.detail.strength = script.detailStrength;
	material.detail.scale = script.detailScale;
	material.detail.quality = script.detailQuality;
	material.detail.normalStrength = script.detailNormalStrength;
	material.detail.normalBlend = script.detailNormalBlend;
	material.macro.strength = script.macroStrength;
	material.macro.scale = script.macroScale;
	material.ambientColour = script.ambientColour;
	material.specularColour = script.specularColour;
	material.transparentColour = script.transparentColour;
	material.reflectiveColour = script.reflectiveColour;
	material.reflectivity = script.reflectivity;
	material.shininess = script.shininess;
	material.shininessStrength = script.shininessStrength;
	material.shadingModel = script.shadingModel;
	material.customShader = script.customShader;
	material.stages = script.stages;
	material.textures = script.textures;
	material.textureLayers = script.textureLayers;
	const auto baseColourSlot = static_cast<std::size_t>(TextureSlot::BaseColour);
	if (!material.stages.empty() && material.textures[baseColourSlot].texture == NoIndex)
		material.textures[baseColourSlot] = material.stages.front().texture;
	const auto normalSlot = static_cast<std::size_t>(TextureSlot::Normal);
	if (material.textures[normalSlot].isBound())
		material.normalScale = material.textures[normalSlot].factor;
	const auto occlusionSlot = static_cast<std::size_t>(TextureSlot::Occlusion);
	if (material.textures[occlusionSlot].isBound())
		material.occlusionStrength = material.textures[occlusionSlot].factor;
	return material;
}

namespace {

/**
 * @brief Formats one float the way the writer emits it.
 * @param value Value to format.
 * @return The shortest decimal text that parses back to @p value.
 *
 * `std::to_chars` gives the shortest round-tripping spelling, which is what makes the
 * writer's output stable (`0.05`, not `0.0500000007450580596923828125`) and keeps
 * `parse(write(parse(text)))` equal to `parse(text)`.
 */
std::string formatFloat(float value)
{
	char buffer[32];
	const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
	if (result.ec != std::errc {})
		return "0";
	return std::string(buffer, result.ptr);
}

/**
 * @brief Writes `<kind> <base> <amplitude> <phase> <frequency>`.
 * @param output Stream to write to.
 * @param wave Waveform to write.
 */
void writeWaveform(std::ostream& output, const WaveformSpec& wave)
{
	output << waveformName(wave.kind) << ' ' << formatFloat(wave.base) << ' '
		   << formatFloat(wave.amplitude) << ' ' << formatFloat(wave.phase) << ' '
		   << formatFloat(wave.frequency);
}

/**
 * @brief Writes one blend state as `blend` or `blendFunc`.
 * @param output Stream to write to.
 * @param indent Indentation of the directive.
 * @param blend State to write.
 */
void writeBlend(std::ostream& output, std::string_view indent, const BlendState& blend)
{
	if (!blend.enabled) {
		output << indent << "blend opaque\n";
		return;
	}
	const bool sharedFactors = blend.srcAlpha == blend.srcColour
		&& blend.dstAlpha == blend.dstColour;
	output << indent << "blendFunc " << blendOpName(blend.colourOp);
	if (blend.alphaOp != blend.colourOp)
		output << ' ' << blendOpName(blend.alphaOp);
	output << ' ' << blendFactorName(blend.srcColour) << ' ' << blendFactorName(blend.dstColour);
	if (!sharedFactors)
		output << ' ' << blendFactorName(blend.srcAlpha) << ' '
			   << blendFactorName(blend.dstAlpha);
	output << '\n';
}

/**
 * @brief Resolves one script-local texture index to its path.
 * @param script Script that owns the table.
 * @param index Index to resolve.
 * @return The path, or an empty string when the index is unresolved.
 */
std::string pathOf(const SurfaceScript& script, std::uint32_t index)
{
	if (index != NoIndex && index < script.texturePaths.size())
		return script.texturePaths[index];
	return {};
}

/**
 * @brief Writes one sampler as `sampler <filter> <wrapS> <wrapT>`.
 * @param output Stream to write to.
 * @param indent Indentation of the directive.
 * @param sampler Sampler to write.
 */
void writeSampler(std::ostream& output, std::string_view indent,
				  const SamplerDescription& sampler)
{
	output << indent << "sampler " << samplerFilteringName(sampler.filtering) << ' '
		   << samplerWrappingName(sampler.wrapS) << ' ' << samplerWrappingName(sampler.wrapT);
	if (sampler.wrapR != Kld::SamplerWrapping::REPEAT || sampler.maxAnisotropy != 1.0f
		|| sampler.lodBias != 0.0f) {
		output << ' ' << samplerWrappingName(sampler.wrapR) << ' '
			   << formatFloat(sampler.maxAnisotropy) << ' ' << formatFloat(sampler.lodBias);
	}
	output << '\n';
}

/**
 * @brief Writes one named-slot texture block.
 * @param output Stream to write to.
 * @param script Script that owns the binding's path.
 * @param slot Slot this block describes.
 * @param binding Binding to write.
 */
void writeTextureBindingFields(std::ostream& output, const SurfaceScript& script,
							  const TextureBinding& binding, std::string_view indent,
							  bool includePath, bool includeSampler, bool includeStack)
{
	if (includeStack && binding.stack != 0)
		output << indent << "stack " << binding.stack << '\n';
	if (includePath && binding.isBound())
		output << indent << "texture \"" << pathOf(script, binding.texture) << "\"\n";
	if (includeSampler && binding.sampler)
		writeSampler(output, indent, *binding.sampler);
	if (binding.texCoord != 0)
		output << indent << "texCoord " << binding.texCoord << '\n';
	if (binding.transform.enabled) {
		output << indent << "uvTransform " << formatFloat(binding.transform.offset.x) << ' '
			   << formatFloat(binding.transform.offset.y) << ' '
			   << formatFloat(binding.transform.scale.x) << ' '
			   << formatFloat(binding.transform.scale.y) << ' '
			   << formatFloat(binding.transform.rotation) << '\n';
	}
	if (binding.factor != 1.0f)
		output << indent << "factor " << formatFloat(binding.factor) << '\n';
	if (binding.op != TextureOp::Multiply)
		output << indent << "textureOp " << textureOpName(binding.op) << '\n';
	if (binding.mapping != TextureMapping::Uv)
		output << indent << "textureMapping " << textureMappingName(binding.mapping) << '\n';
	if (binding.mappingAxis != glm::vec3(0.0f, 1.0f, 0.0f)) {
		output << indent << "mappingAxis " << formatFloat(binding.mappingAxis.x) << ' '
			   << formatFloat(binding.mappingAxis.y) << ' '
			   << formatFloat(binding.mappingAxis.z) << '\n';
	}
	if (binding.flags != 0) {
		output << indent << "texFlags";
		for (const TextureFlag flag : { TextureFlag::Invert, TextureFlag::UseAlpha,
									   TextureFlag::IgnoreAlpha }) {
			if ((binding.flags & textureFlag(flag)) != 0)
				output << ' ' << textureFlagName(flag);
		}
		output << '\n';
	}
}

void writeTextureSlot(std::ostream& output, const SurfaceScript& script, TextureSlot slot,
					  const TextureBinding& binding, bool layer)
{
	if (layer)
		output << "\ttextureLayer " << textureSlotName(slot) << ' ' << binding.stack << "\n\t{\n";
	else
		output << "\ttextureSlot " << textureSlotName(slot) << "\n\t{\n";
	writeTextureBindingFields(output, script, binding, "\t\t", true, true, !layer);
	output << "\t}\n";
}

/**
 * @brief True when a named-slot binding carries anything worth writing.
 * @param binding Binding to inspect.
 * @return True when a path, sampler, transform, texCoord or metadata is set.
 */
bool slotBindingHasContent(const TextureBinding& binding) noexcept
{
	return binding.isBound() || binding.sampler.has_value() || binding.texCoord != 0 ||
		   binding.transform.enabled || binding.factor != 1.0f || binding.stack != 0 ||
		   binding.op != TextureOp::Multiply || binding.mapping != TextureMapping::Uv ||
		   binding.mappingAxis != glm::vec3(0.0f, 1.0f, 0.0f) || binding.flags != 0;
}

/**
 * @brief True when a named-slot binding carries anything besides its texture path.
 * @param binding Binding to inspect.
 * @return True when a sampler, texCoord, transform or legacy metadata is set.
 *
 * The detail slot's path is written by the `detail` directive; this tells the writer whether a
 * `textureSlot detail` block is still needed for the rest.
 */
bool slotBindingHasMetadata(const TextureBinding& binding) noexcept
{
	return binding.sampler.has_value() || binding.texCoord != 0 ||
		   binding.transform.enabled || binding.factor != 1.0f || binding.stack != 0 ||
		   binding.op != TextureOp::Multiply || binding.mapping != TextureMapping::Uv ||
		   binding.mappingAxis != glm::vec3(0.0f, 1.0f, 0.0f) || binding.flags != 0;
}

/**
 * @brief Writes one stage block.
 * @param output Stream to write to.
 * @param script Script that owns the stage.
 * @param stage Stage to write.
 */
void writeCustomShader(std::ostream& output, const char* indent, const CustomShaderSpec& spec)
{
	if (!spec.name.empty())
		output << indent << "shaderProgram \"" << spec.name << "\"\n";
	if (!spec.vertex.empty())
		output << indent << "vertexShader \"" << spec.vertex << "\"\n";
	if (!spec.fragment.empty())
		output << indent << "fragmentShader \"" << spec.fragment << "\"\n";
	if (!spec.geometry.empty())
		output << indent << "geometryShader \"" << spec.geometry << "\"\n";
	if (!spec.tessControl.empty())
		output << indent << "tessControlShader \"" << spec.tessControl << "\"\n";
	if (!spec.tessEval.empty())
		output << indent << "tessEvalShader \"" << spec.tessEval << "\"\n";
	if (!spec.compute.empty())
		output << indent << "computeShader \"" << spec.compute << "\"\n";
	for (std::uint32_t i = 0u; i < 4u; ++i) {
		if ((spec.paramMask & (1u << i)) == 0u)
			continue;
		const glm::fvec4& p = spec.params[i];
		output << indent << "shaderParam " << i << ' ' << formatFloat(p.x) << ' '
			   << formatFloat(p.y) << ' ' << formatFloat(p.z) << ' ' << formatFloat(p.w) << '\n';
	}
}

void writeStage(std::ostream& output, const SurfaceScript& script, const MaterialStage& stage)
{
	output << "\tstage\n\t{\n";
	writeTextureBindingFields(output, script, stage.texture, "\t\t", true, true, true);
	if (!stage.animationFrames.empty()) {
		output << "\t\ttextureAnimation";
		for (const std::uint32_t frame : stage.animationFrames)
			output << " \"" << pathOf(script, frame) << '"';
		output << ' ' << formatFloat(stage.animationFps) << '\n';
	}
	if (stage.uvSource != UvSource::Base)
		output << "\t\tuvSource " << uvSourceName(stage.uvSource) << '\n';
	for (const UvModifier& modifier : stage.uvModifiers) {
		output << "\t\tuvMod " << uvModifierName(modifier.kind);
		switch (modifier.kind) {
		case UvModifierKind::Scroll:
			output << ' ' << formatFloat(modifier.scroll.x) << ' '
				   << formatFloat(modifier.scroll.y);
			break;
		case UvModifierKind::Scale:
			output << ' ' << formatFloat(modifier.scale.x) << ' '
				   << formatFloat(modifier.scale.y);
			break;
		case UvModifierKind::Rotate:
			output << ' ' << formatFloat(modifier.rotateSpeed);
			break;
		case UvModifierKind::Stretch:
			output << ' ' << formatFloat(modifier.stretch) << ' ';
			writeWaveform(output, modifier.wave);
			break;
		case UvModifierKind::Turbulent:
			// The model keeps one scale; the other two arguments are the phase pair the
			// Quake form took and this dialect no longer distinguishes.
			output << ' ' << formatFloat(modifier.turbulenceScale) << " 0 0";
			break;
		}
		output << '\n';
	}
	if (stage.colour.source != ColourSource::Identity) {
		output << "\t\tcolourGen " << colourSourceName(stage.colour.source);
		if (stage.colour.source == ColourSource::Exact)
			output << ' ' << formatFloat(stage.colour.exact.r) << ' '
				   << formatFloat(stage.colour.exact.g) << ' '
				   << formatFloat(stage.colour.exact.b);
		else if (stage.colour.source == ColourSource::Wave) {
			output << ' ';
			writeWaveform(output, stage.colour.wave);
		}
		output << '\n';
	}
	if (stage.alpha.source != AlphaSource::Identity) {
		output << "\t\talphaGen " << alphaSourceName(stage.alpha.source);
		if (stage.alpha.source == AlphaSource::Constant)
			output << ' ' << formatFloat(stage.alpha.constant);
		else if (stage.alpha.source == AlphaSource::Wave) {
			output << ' ';
			writeWaveform(output, stage.alpha.wave);
		}
		output << '\n';
	}
	for (const Deform& deform : stage.deforms) {
		output << "\t\tdeform " << deformKindName(deform.kind);
		switch (deform.kind) {
		case DeformKind::Wave:
		case DeformKind::Normal:
			output << ' ' << formatFloat(deform.spread) << ' ';
			writeWaveform(output, deform.wave);
			break;
		case DeformKind::Bulge:
			output << ' ' << formatFloat(deform.spread);
			break;
		case DeformKind::Move:
			output << ' ' << formatFloat(deform.move.x) << ' ' << formatFloat(deform.move.y)
				   << ' ' << formatFloat(deform.move.z) << ' ';
			writeWaveform(output, deform.wave);
			break;
		case DeformKind::AutoSprite:
			break;
		}
		output << '\n';
	}
	if (stage.depthWrite)
		output << "\t\tdepthWrite " << (*stage.depthWrite ? "on" : "off") << '\n';
	if (stage.blend)
		writeBlend(output, "\t\t", *stage.blend);
	writeCustomShader(output, "\t\t", stage.customShader);
	output << "\t}\n";
}

/**
 * @brief Writes one surface block.
 * @param output Stream to write to.
 * @param script Surface to write.
 *
 * Only fields that differ from a default-constructed @ref RenderState are emitted, so the
 * output is minimal without being lossy: the parser restores the omitted fields to exactly
 * those defaults.
 */
void writeSurface(std::ostream& output, const SurfaceScript& script)
{
	const RenderState defaults;
	output << script.name << "\n{\n";
	for (const SurfaceFlag flag : allSurfaceFlags()) {
		if (hasSurfaceFlag(script.surfaceFlags, flag))
			output << "\tsurfaceParm " << surfaceFlagName(flag) << '\n';
	}
	if (script.legacy.autoSprite2)
		output << "\tautosprite2\n";
	if (script.legacy.projectionShadow)
		output << "\tprojectionShadow\n";
	if (script.legacy.noMipmaps)
		output << "\tnomipmaps\n";
	if (script.legacy.noPicMip)
		output << "\tnopicmip\n";
	if (script.legacy.clampTime)
		output << "\tclampTime\n";
	if (script.legacy.entityMergable)
		output << "\tentityMergable\n";
	if (script.legacy.tessSize != 0u)
		output << "\ttesssize " << script.legacy.tessSize << '\n';
	if (!script.editorImage.empty())
		output << "\teditorImage \"" << script.editorImage << "\"\n";
	if (script.sampler)
		writeSampler(output, "\t", *script.sampler);
	if (script.state.cull != defaults.cull)
		output << "\tcull " << cullModeName(script.state.cull) << '\n';
	if (!script.state.depth.testEnabled) {
		output << "\tdepthTest off";
		if (script.state.depth.compare != defaults.depth.compare)
			output << ' ' << compareOpName(script.state.depth.compare);
		output << '\n';
	} else if (script.state.depth.compare != defaults.depth.compare) {
		output << "\tdepthTest " << compareOpName(script.state.depth.compare) << '\n';
	}
	if (script.state.depth.writeEnabled != defaults.depth.writeEnabled)
		output << "\tdepthWrite " << (script.state.depth.writeEnabled ? "on" : "off") << '\n';
	if (script.state.alphaTest.enabled != defaults.alphaTest.enabled
		|| script.state.alphaTest.compare != defaults.alphaTest.compare
		|| script.state.alphaTest.reference != defaults.alphaTest.reference) {
		if (!script.state.alphaTest.enabled) {
			output << "\talphaTest off";
			if (script.state.alphaTest.compare != defaults.alphaTest.compare
				|| script.state.alphaTest.reference != defaults.alphaTest.reference) {
				output << ' ' << compareOpName(script.state.alphaTest.compare) << ' '
					   << formatFloat(script.state.alphaTest.reference);
			}
			output << '\n';
		} else {
			output << "\talphaTest " << compareOpName(script.state.alphaTest.compare) << ' '
				   << formatFloat(script.state.alphaTest.reference) << '\n';
		}
	}
	if (script.state.blend.enabled)
		writeBlend(output, "\t", script.state.blend);
	if (script.state.polygonOffset)
		output << "\tpolygonOffset " << formatFloat(script.state.polygonOffsetFactor) << ' '
			   << formatFloat(script.state.polygonOffsetUnits) << '\n';
	if (script.state.queue != defaults.queue || script.state.queueOffset != 0) {
		output << "\tqueue " << renderQueueName(script.state.queue);
		if (script.state.queueOffset != 0)
			output << ' ' << static_cast<int>(script.state.queueOffset);
		output << '\n';
	}
	if (script.state.fog != defaults.fog)
		output << "\tfog " << (script.state.fog ? "on" : "off") << '\n';
	if (script.state.wireframe != defaults.wireframe)
		output << "\twireframe " << (script.state.wireframe ? "on" : "off") << '\n';
	if (script.state.colourWriteMask != defaults.colourWriteMask)
		output << "\tcolourWriteMask " << static_cast<int>(script.state.colourWriteMask) << '\n';
	if (script.baseColourFactor != glm::vec4(1.0f)) {
		output << "\tbaseColour " << formatFloat(script.baseColourFactor.r) << ' '
			   << formatFloat(script.baseColourFactor.g) << ' '
			   << formatFloat(script.baseColourFactor.b);
		if (script.baseColourFactor.a != 1.0f)
			output << ' ' << formatFloat(script.baseColourFactor.a);
		output << '\n';
	}
	if (script.metallicFactor != 0.0f)
		output << "\tmetallic " << formatFloat(script.metallicFactor) << '\n';
	if (script.roughnessFactor != 1.0f)
		output << "\troughness " << formatFloat(script.roughnessFactor) << '\n';
	if (script.emissiveFactor != glm::vec3(0.0f)) {
		output << "\temissive " << formatFloat(script.emissiveFactor.r) << ' '
			   << formatFloat(script.emissiveFactor.g) << ' '
			   << formatFloat(script.emissiveFactor.b) << '\n';
	}
	if (script.emissiveStrength != 1.0f)
		output << "\temissiveStrength " << formatFloat(script.emissiveStrength) << '\n';
	if (script.normalScale != 1.0f)
		output << "\tnormalScale " << formatFloat(script.normalScale) << '\n';
	if (script.occlusionStrength != 1.0f)
		output << "\tocclusionStrength " << formatFloat(script.occlusionStrength) << '\n';
	if (script.ambientColour != glm::vec3(0.0f))
		output << "\tambient " << formatFloat(script.ambientColour.r) << ' '
			   << formatFloat(script.ambientColour.g) << ' '
			   << formatFloat(script.ambientColour.b) << '\n';
	if (script.specularColour != glm::vec3(0.0f))
		output << "\tspecularColour " << formatFloat(script.specularColour.r) << ' '
			   << formatFloat(script.specularColour.g) << ' '
			   << formatFloat(script.specularColour.b) << '\n';
	if (script.transparentColour != glm::vec3(0.0f))
		output << "\ttransparent " << formatFloat(script.transparentColour.r) << ' '
			   << formatFloat(script.transparentColour.g) << ' '
			   << formatFloat(script.transparentColour.b) << '\n';
	if (script.reflectiveColour != glm::vec3(0.0f))
		output << "\treflective " << formatFloat(script.reflectiveColour.r) << ' '
			   << formatFloat(script.reflectiveColour.g) << ' '
			   << formatFloat(script.reflectiveColour.b) << '\n';
	if (script.reflectivity != 0.0f)
		output << "\treflectivity " << formatFloat(script.reflectivity) << '\n';
	if (script.shininess != 0.0f)
		output << "\tshininess " << formatFloat(script.shininess) << '\n';
	if (script.shininessStrength != 1.0f)
		output << "\tshininessStrength " << formatFloat(script.shininessStrength) << '\n';
	if (script.shadingModel != ShadingModel::Pbr)
		output << "\tshadingModel " << shadingModelName(script.shadingModel) << '\n';
	writeCustomShader(output, "\t", script.customShader);
	// The extension parameters (§5.1), written only when they differ from the inert default, so a
	// script without them round-trips byte for byte.
	const SurfaceScript& fields = script;
	if (fields.clearcoatFactor != 0.0f || fields.clearcoatRoughness != 0.0f
		|| fields.clearcoatNormalScale != 1.0f) {
		output << "\tclearcoat " << formatFloat(fields.clearcoatFactor) << ' '
			   << formatFloat(fields.clearcoatRoughness);
		if (fields.clearcoatNormalScale != 1.0f)
			output << ' ' << formatFloat(fields.clearcoatNormalScale);
		output << '\n';
	}
	if (fields.sheenColourFactor != glm::vec3(0.0f) || fields.sheenRoughness != 0.0f) {
		output << "\tsheen " << formatFloat(fields.sheenColourFactor.r) << ' '
			   << formatFloat(fields.sheenColourFactor.g) << ' '
			   << formatFloat(fields.sheenColourFactor.b) << ' '
			   << formatFloat(fields.sheenRoughness) << '\n';
	}
	if (fields.transmissionFactor != 0.0f)
		output << "\ttransmission " << formatFloat(fields.transmissionFactor) << '\n';
	if (fields.thicknessFactor != 0.0f
		|| std::isfinite(fields.attenuationDistance)
		|| fields.attenuationColour != glm::vec3(1.0f)) {
		if (std::isfinite(fields.attenuationDistance)) {
			output << "\tvolume " << formatFloat(fields.thicknessFactor) << ' '
				   << formatFloat(fields.attenuationDistance) << ' '
				   << formatFloat(fields.attenuationColour.r) << ' '
				   << formatFloat(fields.attenuationColour.g) << ' '
				   << formatFloat(fields.attenuationColour.b) << '\n';
		} else if (fields.attenuationColour != glm::vec3(1.0f)) {
			output << "\tvolume " << formatFloat(fields.thicknessFactor) << " inf "
				   << formatFloat(fields.attenuationColour.r) << ' '
				   << formatFloat(fields.attenuationColour.g) << ' '
				   << formatFloat(fields.attenuationColour.b) << '\n';
		} else {
			output << "\tvolume " << formatFloat(fields.thicknessFactor) << '\n';
		}
	}
	if (fields.ior != 1.5f)
		output << "\tior " << formatFloat(fields.ior) << '\n';
	if (fields.iridescenceFactor != 0.0f || fields.iridescenceIor != 1.3f
		|| fields.iridescenceThicknessMinimum != 100.0f
		|| fields.iridescenceThicknessMaximum != 400.0f) {
		output << "\tiridescence " << formatFloat(fields.iridescenceFactor) << ' '
			   << formatFloat(fields.iridescenceIor) << ' '
			   << formatFloat(fields.iridescenceThicknessMinimum) << ' '
			   << formatFloat(fields.iridescenceThicknessMaximum) << '\n';
	}
	if (fields.anisotropyStrength != 0.0f || fields.anisotropyRotation != 0.0f) {
		output << "\tanisotropy " << formatFloat(fields.anisotropyStrength) << ' '
			   << formatFloat(fields.anisotropyRotation) << '\n';
	}
	if (fields.dispersion > 0.0f)
		output << "\tdispersion " << formatFloat(fields.dispersion) << '\n';
	if (fields.refractionMode != RefractionMode::ScreenSpace)
		output << "\trefractionMode " << refractionModeName(fields.refractionMode) << '\n';
	if (fields.refractionType != RefractionType::Solid)
		output << "\trefractionType " << refractionTypeName(fields.refractionType) << '\n';
	if (fields.specularFactor != 1.0f || fields.specularColourFactor != glm::vec3(1.0f)) {
		output << "\tspecular " << formatFloat(fields.specularFactor) << ' '
			   << formatFloat(fields.specularColourFactor.r) << ' '
			   << formatFloat(fields.specularColourFactor.g) << ' '
			   << formatFloat(fields.specularColourFactor.b) << '\n';
	}
	if (script.scatterStrength != 0.0f || script.multiscatterColourFactor != glm::vec3(1.0f)
		|| script.scatterAnisotropy != 0.0f) {
		output << "\tscatter " << formatFloat(script.scatterStrength) << ' '
			   << formatFloat(script.multiscatterColourFactor.r) << ' '
			   << formatFloat(script.multiscatterColourFactor.g) << ' '
			   << formatFloat(script.multiscatterColourFactor.b) << ' '
			   << formatFloat(script.scatterAnisotropy) << '\n';
	}
	if (script.heightScale != 0.0f || script.parallaxSilhouetteClip
		|| script.parallaxCurvedHorizon || script.parallaxSelfShadow != 0.0f
		|| script.parallaxSteps != 16u || script.parallaxCurvature != glm::vec2(0.0f)) {
		output << "\tparallax " << formatFloat(script.heightScale);
		if (script.parallaxSteps != 16u)
			output << " steps " << script.parallaxSteps;
		if (script.parallaxSelfShadow != 0.0f)
			output << " selfShadow " << formatFloat(script.parallaxSelfShadow);
		if (script.parallaxCurvature != glm::vec2(0.0f))
			output << " curvature " << formatFloat(script.parallaxCurvature.x) << ' '
				   << formatFloat(script.parallaxCurvature.y);
		if (script.parallaxSilhouetteClip)
			output << " silhouette";
		if (script.parallaxCurvedHorizon)
			output << " curved";
		output << '\n';
	}
	const std::size_t detailSlot = static_cast<std::size_t>(TextureSlot::Detail);
	const TextureBinding& detailBinding = script.textures[detailSlot];
	if (detailBinding.isBound()) {
		output << "\tdetail \"" << pathOf(script, detailBinding.texture) << "\" "
			   << formatFloat(script.detailScale);
		if (script.detailStrength != 0.5f || script.detailQuality != DetailQuality::Full)
			output << ' ' << formatFloat(script.detailStrength);
		if (script.detailQuality != DetailQuality::Full)
			output << ' ' << detailQualityName(script.detailQuality);
		output << '\n';
	}
	const std::size_t detailNormalSlot = static_cast<std::size_t>(TextureSlot::DetailNormal);
	if (script.textures[detailNormalSlot].isBound()) {
		output << "\tdetailNormal \""
			   << pathOf(script, script.textures[detailNormalSlot].texture) << "\" "
			   << formatFloat(script.detailNormalStrength);
		if (script.detailNormalBlend != DetailNormalBlend::Reoriented)
			output << ' ' << detailNormalBlendName(script.detailNormalBlend);
		output << '\n';
	}
	const std::size_t macroSlot = static_cast<std::size_t>(TextureSlot::Macro);
	if (script.textures[macroSlot].isBound()) {
		output << "\tmacro \"" << pathOf(script, script.textures[macroSlot].texture) << "\" "
			   << formatFloat(script.macroScale) << ' ' << formatFloat(script.macroStrength) << '\n';
	}
	for (std::size_t index = 0; index < script.textures.size(); ++index) {
		const auto slot = static_cast<TextureSlot>(index);
		if ((slot == TextureSlot::Detail || slot == TextureSlot::Macro
				|| slot == TextureSlot::DetailNormal)
			&& script.textures[index].isBound()
			&& !slotBindingHasMetadata(script.textures[index]))
			continue; // the `detail`/`macro`/`detailNormal` lines already carry the path and factors
		if (slotBindingHasContent(script.textures[index]))
			writeTextureSlot(output, script, slot, script.textures[index], false);
	}
	for (const TextureLayer& layer : script.textureLayers)
		writeTextureSlot(output, script, layer.slot, layer.binding, true);
	for (const MaterialStage& stage : script.stages)
		writeStage(output, script, stage);
	output << "}\n\n";
}

} // namespace

void writeSurfaceScripts(std::ostream& output, std::span<const SurfaceScript> surfaces)
{
	for (const SurfaceScript& script : surfaces)
		writeSurface(output, script);
}

} // namespace Material
} // namespace Lotte
