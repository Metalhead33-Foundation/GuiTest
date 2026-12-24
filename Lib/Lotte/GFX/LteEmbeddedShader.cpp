/**
 * @file LteEmbeddedShader.cpp
 * @brief Lookup over the table `ShaderGen` generates.
 *
 * The generated pair (`LotteShaders.hpp` / `LotteShaders.cpp`) lives in the build
 * tree and is what actually holds the words; this file is the hand-written half, so
 * the table's shape stays a detail of the generator and the public API stays stable.
 */
#include "LteEmbeddedShader.hpp"
#include "LotteShaders.hpp"
#include <stdexcept>
#include <string>

namespace Lotte {
namespace Gfx {

Kld::ShaderBinaryDescriptor EmbeddedShader::descriptor() const noexcept
{
	return { stage, words, wordCount };
}

std::span<const EmbeddedShader> embeddedShaders() noexcept
{
	return { detail::kEmbeddedShaders, detail::kEmbeddedShaderCount };
}

const EmbeddedShader* findEmbeddedShader(std::string_view name) noexcept
{
	for (const EmbeddedShader& shader : embeddedShaders()) {
		if (name == shader.name) {
			return &shader;
		}
	}
	return nullptr;
}

const EmbeddedShader& embeddedShader(std::string_view name)
{
	if (const EmbeddedShader* shader = findEmbeddedShader(name)) {
		return *shader;
	}
	std::string message = "Lotte::Gfx::embeddedShader: no module named '";
	message.append(name);
	message.append("' in this build; available:");
	for (const EmbeddedShader& shader : embeddedShaders()) {
		message.append("\n  ");
		message.append(shader.name);
	}
	throw std::out_of_range(message);
}

std::string_view embeddedShaderToolchainTag() noexcept
{
	return detail::kEmbeddedShaderToolchainTag;
}

} // namespace Gfx
} // namespace Lotte
