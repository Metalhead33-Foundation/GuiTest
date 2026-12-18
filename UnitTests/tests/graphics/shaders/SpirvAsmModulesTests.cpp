/**
 * @file SpirvAsmModulesTests.cpp
 * @brief Milestones (i)-(iii) of `docs/graphics/SPIRV_ASM.md`, checked in-process.
 *
 * The modules are assembled at run time from `uint32_t`s - no compiler, no text, no
 * build step - and then checked the way a real one would be: SPIRV-Tools validates
 * them as Vulkan 1.0 SPIR-V, SPIRV-Cross reflects their bindings, the tree's own
 * SPIR-V -> GLSL path translates them, and a null `Kld::Device` receives them
 * through the HAL boundary unchanged.
 *
 * The CLI checks the document promises (`spirv-val`, `spirv-cross --reflect`) are the
 * same calls through the same libraries, so a green suite means the artefacts are
 * what the note says they are.
 */
#include <catch2/catch_test_macros.hpp>
#include <KaldiGLCommon/GlSpirvShader.hpp>
#include <SpirvAsm/BuiltinModules.hpp>
#include "support/NullDevice.hpp"
#include <spirv-tools/libspirv.hpp>
#include <spirv_cross/spirv_cross.hpp>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <system_error>
#include <string>
#include <utility>
#include <vector>

namespace {

/** @brief SPIR-V magic number from the Khronos specification. */
constexpr std::uint32_t kSpirvMagic = 0x07230203u;

/**
 * @brief Validates a module as Vulkan 1.0 SPIR-V.
 * @return The validator's diagnostics; empty means the module is valid.
 */
std::string validate(const std::vector<std::uint32_t>& words)
{
	spvtools::SpirvTools validator(SPV_ENV_VULKAN_1_0);
	std::string diagnostics;
	validator.SetMessageConsumer([&diagnostics](spv_message_level_t, const char*,
										 const spv_position_t& position, const char* message) {
		diagnostics.append(std::to_string(position.index));
		diagnostics.append(": ");
		diagnostics.append(message != nullptr ? message : "");
		diagnostics.push_back('\n');
	});
	validator.Validate(words);
	return diagnostics;
}

/** @brief The (set, binding) pair of the module's single storage buffer. */
std::pair<std::uint32_t, std::uint32_t> storageBufferBinding(
		const std::vector<std::uint32_t>& words)
{
	spirv_cross::Compiler compiler(words);
	const spirv_cross::ShaderResources resources = compiler.get_shader_resources();
	REQUIRE(resources.storage_buffers.size() == 1);
	const spirv_cross::Resource& buffer = resources.storage_buffers.front();
	return {compiler.get_decoration(buffer.id, spv::DecorationDescriptorSet),
			compiler.get_decoration(buffer.id, spv::DecorationBinding)};
}

/**
 * @brief Writes a module to the build tree so the CLI checks can be re-run.
 * @param name File name inside `SPIRV_ASM_MODULE_DIR` (for example `minimal.spv`).
 * @param words The module words.
 *
 * `docs/graphics/SPIRV_ASM.md` quotes `spirv-val` and `spirv-cross --reflect` on
 * these exact files, so the note and the suite cannot drift apart: if the words
 * change, the files change with them.
 */
void writeModule(const char* name, const std::vector<std::uint32_t>& words)
{
	const std::filesystem::path directory = SPIRV_ASM_MODULE_DIR;
	std::error_code failure;
	std::filesystem::create_directories(directory, failure);
	std::ofstream stream(directory / name, std::ios::binary | std::ios::trunc);
	REQUIRE(stream.good());
	stream.write(reinterpret_cast<const char*>(words.data()),
			static_cast<std::streamsize>(words.size() * sizeof(std::uint32_t)));
	CHECK(stream.good());
}

}

TEST_CASE("Milestone (i): a do-nothing compute module validates and reaches a device",
		"[spirv][asm][milestone-i]")
{
	const std::vector<std::uint32_t> words = Spirv::minimalComputeModule();
	writeModule("minimal_compute.spv", words);

	// Done criterion: `spirv-val` passes and the module stays under 60 words.
	REQUIRE(words.size() > 5);
	CHECK(words.size() < 60);
	INFO("spirv-val said:\n" << validate(words));
	CHECK(validate(words).empty());

	// Header: magic, SPIR-V 1.0, bound one past the highest id.
	CHECK(words[0] == kSpirvMagic);
	CHECK(words[1] == 0x00010000u);
	CHECK(words[3] > 1);

	// The module travels through the HAL unchanged: a null backend is a device, and
	// this is the "runs it on a Null-backend / headless test" half of the milestone.
	UnitTests::Support::NullDevice device;
	const Kld::ShaderBinaryDescriptor shader{Kld::ShaderStage::Compute, words.data(),
			words.size()};
	Kld::GfxOp op{};
	op.opcode = Kld::Opcode::CreateComputePipeline;
	op.opt.opCreateComputePipeline.id = 1;
	op.opt.opCreateComputePipeline.name = "spirv-asm.minimal-compute";
	op.opt.opCreateComputePipeline.shader = &shader;
	op.opt.opCreateComputePipeline.bindingLayout = nullptr;

	CHECK(device.processCommandQueue(std::span<const Kld::GfxOp>(&op, 1)).ok());
	CHECK(device.commandCount() == 1);
	CHECK(device.pipelineCount() == 1);
	CHECK(device.shaderWords() == words);
	CHECK_FALSE(device.capabilities().supportsCompute);
}

TEST_CASE("Milestone (ii): a vertex module reads positions from a storage buffer",
		"[spirv][asm][milestone-ii]")
{
	const std::vector<std::uint32_t> words = Spirv::storageBufferVertexModule();
	writeModule("storage_vertex.spv", words);

	INFO("spirv-val said:\n" << validate(words));
	REQUIRE(validate(words).empty());

	// Reflection sees exactly one SSBO, at the descriptor the module decorated.
	const auto [set, binding] = storageBufferBinding(words);
	CHECK(set == 0);
	CHECK(binding == 0);

	// The real OpenGL path accepts it and keeps that binding.
	const std::string glsl = GL::spirvToGlsl(words);
	CAPTURE(glsl);
	CHECK(glsl.find("layout(binding = 0") != std::string::npos);
	CHECK(glsl.find("gl_Position") != std::string::npos);
	CHECK(glsl.find("gl_VertexID") != std::string::npos);
}

TEST_CASE("Milestone (iii): a fragment module writes a constant colour",
		"[spirv][asm][milestone-iii]")
{
	const std::vector<std::uint32_t> words = Spirv::constantColourFragmentModule();
	writeModule("constant_fragment.spv", words);

	INFO("spirv-val said:\n" << validate(words));
	REQUIRE(validate(words).empty());

	// Reflection: one stage output, at location 0.
	spirv_cross::Compiler compiler(words);
	const spirv_cross::ShaderResources resources = compiler.get_shader_resources();
	REQUIRE(resources.stage_outputs.size() == 1);
	CHECK(compiler.get_decoration(resources.stage_outputs.front().id,
				  spv::DecorationLocation) == 0);

	// SPIRV-Cross to GLSL succeeds and keeps the value.
	const std::string glsl = GL::spirvToGlsl(words);
	CAPTURE(glsl);
	CHECK(glsl.find("out vec4") != std::string::npos);
	CHECK(glsl.find("vec4(1.0, 0.5, 0.25, 1.0)") != std::string::npos);
}
