#ifndef SPIRV_MODULEWRITER_HPP
#define SPIRV_MODULEWRITER_HPP
/**
 * @file ModuleWriter.hpp
 * @brief Word-level writer for hand-assembled SPIR-V modules.
 *
 * This is the bottom layer of the `SpirvAsm` experiment: it packs instructions
 * into the `uint32_t` layout SPIR-V requires (`word count << 16 | opcode`), tracks
 * the module's id bound and writes the five-word header. Nothing above it knows
 * about opcodes, and nothing below it knows about shaders - the same writer would
 * assemble a kernel as a fragment stage.
 *
 * @note This is **not** a compiler and must not grow into one: no text input is
 * accepted, ever. The nodes of `Graph/` are the intended source of truth
 * (`docs/graphics/SPIRV_ASM.md`), and a module is assembled from them in memory.
 */
#include <spirv/1.0/spirv.hpp11>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <string_view>
#include <vector>

namespace Spirv {

/** @brief One SPIR-V word: an opcode, an id, a literal or an operand. */
using Word = std::uint32_t;

/**
 * @brief Widens a SPIR-V enumerator (`spv::Capability`, `spv::ExecutionModel`, ...) to a word.
 *
 * `spirv.hpp11` declares every enumeration as an `enum class`, which is what stops
 * an id being passed where a storage class belongs; this is the one explicit
 * conversion the writer's API needs.
 */
template <typename Enum>
constexpr Word word(Enum value)
{
	return static_cast<Word>(value);
}

/**
 * @brief Accumulates the instruction stream of one module and writes its header.
 *
 * Ids are allocated by the writer, so callers never invent one by hand: a wrong
 * id is the failure a validator reports least usefully. Instructions are emitted
 * in call order, which is also the order the specification requires for
 * declarations (capabilities, then memory model, then types, then functions).
 *
 * @code
 * Spirv::ModuleWriter writer;
 * const auto main = writer.allocateId();
 * writer.op(spv::Op::OpCapability, {static_cast<Word>(spv::Capability::Shader)});
 * @endcode
 */
class ModuleWriter {
public:
	/** @brief Creates a writer with the id bound at 1 (the first legal id). */
	ModuleWriter() = default;

	/**
	 * @brief Allocates the next free id.
	 * @return The allocated id; ids are never reused within a module.
	 */
	Word allocateId();

	/**
	 * @brief Appends one instruction.
	 * @param opcode SPIR-V opcode, from `spv::Op`.
	 * @param operands Operands in specification order, already widened to words.
	 *
	 * The word count is derived from the operand list, so the commonest way to
	 * write an invalid module (a wrong leading word count) cannot happen here.
	 */
	void op(spv::Op opcode, std::initializer_list<Word> operands = {});

	/**
	 * @brief Appends an instruction that carries a null-terminated literal string.
	 * @param opcode SPIR-V opcode (for example `OpEntryPoint` or `OpName`).
	 * @param prefix Operands before the id (`OpEntryPoint`'s execution model, for
	 *        example - which is why the id cannot simply be the first operand).
	 * @param id The instruction's id operand.
	 * @param name The literal, padded to a word boundary with zero bytes.
	 * @param suffix Operands after the literal (`OpEntryPoint`'s interface ids).
	 */
	void opWithName(spv::Op opcode, std::initializer_list<Word> prefix, Word id,
			std::string_view name, std::initializer_list<Word> suffix = {});

	/**
	 * @brief Appends an instruction whose only operand is a literal string.
	 * @param opcode SPIR-V opcode (`OpExtension`, `OpSourceExtension`).
	 * @param name The literal, padded to a word boundary with zero bytes.
	 *
	 * `OpExtension` is the one instruction the header needs besides `OpCapability`
	 * that has neither an id nor a numeric operand.
	 */
	void opLiteralString(spv::Op opcode, std::string_view name);

	/**
	 * @brief Appends an instruction whose operand list is not known at compile time.
	 * @param opcode SPIR-V opcode.
	 * @param operands Operands in specification order.
	 *
	 * Used by the graph layer, where a decoration's operand count depends on the
	 * node being emitted; the type-safe overloads above stay the default.
	 */
	void opSpan(spv::Op opcode, std::span<const Word> operands);

	/** @brief The highest id allocated so far, plus one (SPIR-V's `bound`). */
	[[nodiscard]] Word bound() const { return m_nextId; }

	/** @brief Number of instructions emitted so far, header excluded. */
	[[nodiscard]] std::size_t instructionCount() const { return m_instructions.size(); }

	/**
	 * @brief Produces the complete module: magic, version, generator, bound, schema.
	 * @param version The `0x00MMmm00` version word; 1.0 by default, because
	 *        Vulkan 1.0 - the tree's floor - accepts nothing newer.
	 * @return The module words, ready for `spirv-val`, SPIRV-Cross or Kaldi.
	 */
	[[nodiscard]] std::vector<Word> finish(Word version = 0x00010000u) const;

private:
	std::vector<Word> m_instructions;
	Word m_nextId = 1;
};

}
#endif // SPIRV_MODULEWRITER_HPP
