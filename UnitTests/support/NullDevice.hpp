#ifndef UNITTESTS_SUPPORT_NULLDEVICE_HPP
#define UNITTESTS_SUPPORT_NULLDEVICE_HPP
/**
 * @file NullDevice.hpp
 * @brief A `Kld::Device` that validates nothing and records what it was handed.
 *
 * Kaldi has no null backend of its own, which is why this lives in the test support
 * directory rather than in the library: milestone (i) of
 * `docs/graphics/SPIRV_ASM.md` asks for a module to be *loaded and run* on a null
 * backend, and "run" here means "travelled through the HAL boundary whole". The
 * device accepts every command, counts them, and copies the shader words of the
 * last pipeline it was given, so a test can compare them with what it emitted.
 *
 * If a second module ever needs one, this graduates to `Kaldi/KldNullDevice.hpp` -
 * until then it is support code, and it has no behaviour worth freezing.
 */
#include <Kaldi/KldDevice.hpp>
#include <Kaldi/KldHal.hpp>
#include <cstdint>
#include <span>
#include <vector>

namespace UnitTests::Support {

/** @brief A device that keeps the last submitted shader module and counts ops. */
class NullDevice final : public Kld::Device {
public:
	/** @brief A detached capability snapshot: no limits, nothing supported. */
	[[nodiscard]] const Kld::HalCapabilities& capabilities() const override
	{
		return m_capabilities;
	}

	/**
	 * @brief Accepts a command span, counting ops and capturing shader words.
	 * @param commands The submitted span, valid for the duration of the call.
	 * @return `Kld::HalOk`, always: this device has nothing to fail at.
	 */
	Kld::HalStatus processCommandQueue(std::span<const Kld::GfxOp> commands) override
	{
		m_commandCount = 0;
		m_pipelineCount = 0;
		m_shaderWords.clear();
		for (const Kld::GfxOp& op : commands) {
			++m_commandCount;
			switch (op.opcode) {
			case Kld::Opcode::CreatePipeline:
				++m_pipelineCount;
				capture(op.opt.opCreatePipeline.shaderBinaries,
						op.opt.opCreatePipeline.shaderBinaryCount);
				break;
			case Kld::Opcode::CreateComputePipeline:
				++m_pipelineCount;
				capture(op.opt.opCreateComputePipeline.shader, 1);
				break;
			default:
				break;
			}
		}
		return Kld::HalOk;
	}

	/** @brief How many commands the last span carried. */
	[[nodiscard]] std::uint32_t commandCount() const { return m_commandCount; }
	/** @brief How many of those created a pipeline. */
	[[nodiscard]] std::uint32_t pipelineCount() const { return m_pipelineCount; }
	/** @brief The words of the last pipeline's first stage, copied out of the span. */
	[[nodiscard]] const std::vector<std::uint32_t>& shaderWords() const { return m_shaderWords; }

private:
	/** @brief Copies the first descriptor's words, so the test outlives the span. */
	void capture(const Kld::ShaderBinaryDescriptor* binaries, std::uint32_t count)
	{
		if (binaries == nullptr || count == 0 || binaries[0].spirv == nullptr) {
			return;
		}
		m_shaderWords.assign(binaries[0].spirv, binaries[0].spirv + binaries[0].wordCount);
	}

	Kld::HalCapabilities m_capabilities = Kld::halCapabilitiesNone();
	std::uint32_t m_commandCount = 0;
	std::uint32_t m_pipelineCount = 0;
	std::vector<std::uint32_t> m_shaderWords;
};

}
#endif // UNITTESTS_SUPPORT_NULLDEVICE_HPP
