/**
 * @file ModuleWriter.cpp
 * @brief Implementation of the word-level SPIR-V writer.
 */
#include "ModuleWriter.hpp"
#include <cstring>

namespace {

/** @brief Bits 16..31 of the first word hold the instruction's total word count. */
constexpr unsigned kWordCountShift = 16u;
/** @brief Bits 0..15 of the first word hold the opcode. */
constexpr Spirv::Word kOpcodeMask = 0xFFFFu;

}

namespace Spirv {

Word ModuleWriter::allocateId()
{
	return m_nextId++;
}

void ModuleWriter::op(spv::Op opcode, std::initializer_list<Word> operands)
{
	// Word 0: (word count << 16) | opcode. The count includes this word.
	m_instructions.push_back(static_cast<Word>((operands.size() + 1) << kWordCountShift) |
			(static_cast<Word>(opcode) & kOpcodeMask));
	m_instructions.insert(m_instructions.end(), operands.begin(), operands.end());
}

void ModuleWriter::opLiteralString(spv::Op opcode, std::string_view name)
{
	// Same padding rule as opWithName(), without an id operand.
	const std::size_t literalWords = (name.size() + 1 + 3) / 4;
	const Word totalWords = static_cast<Word>(1 + literalWords);
	m_instructions.push_back((totalWords << kWordCountShift) |
			(static_cast<Word>(opcode) & kOpcodeMask));
	const std::size_t first = m_instructions.size();
	m_instructions.resize(first + literalWords, 0u);
	std::memcpy(&m_instructions[first], name.data(), name.size());
}

void ModuleWriter::opSpan(spv::Op opcode, std::span<const Word> operands)
{
	m_instructions.push_back(static_cast<Word>((operands.size() + 1) << kWordCountShift) |
			(static_cast<Word>(opcode) & kOpcodeMask));
	m_instructions.insert(m_instructions.end(), operands.begin(), operands.end());
}

void ModuleWriter::opWithName(spv::Op opcode, std::initializer_list<Word> prefix, Word id,
		std::string_view name, std::initializer_list<Word> suffix)
{
	static_assert(sizeof(char) == 1, "a SPIR-V literal is a byte string");
	// The literal occupies whole words: one terminator byte, then zero padding.
	const std::size_t literalWords = (name.size() + 1 + 3) / 4;
	const Word totalWords =
			static_cast<Word>(1 + prefix.size() + 1 + literalWords + suffix.size());
	m_instructions.push_back((totalWords << kWordCountShift) |
			(static_cast<Word>(opcode) & kOpcodeMask));
	m_instructions.insert(m_instructions.end(), prefix.begin(), prefix.end());
	m_instructions.push_back(id);
	const std::size_t first = m_instructions.size();
	m_instructions.resize(first + literalWords, 0u);
	std::memcpy(&m_instructions[first], name.data(), name.size());
	m_instructions.insert(m_instructions.end(), suffix.begin(), suffix.end());
}

std::vector<Word> ModuleWriter::finish(Word version) const
{
	std::vector<Word> module;
	module.reserve(m_instructions.size() + 5);
	module.push_back(0x07230203u); // magic: little-endian SPIR-V
	module.push_back(version);     // 0x00010000 = SPIR-V 1.0
	module.push_back(0x00000000u); // generator word: 0 because this writes no tool id
	module.push_back(m_nextId);    // bound: one past the highest id used
	module.push_back(0u);          // reserved for instruction schema
	module.insert(module.end(), m_instructions.begin(), m_instructions.end());
	return module;
}

}
