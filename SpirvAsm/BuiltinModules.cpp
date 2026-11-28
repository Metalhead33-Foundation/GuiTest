/**
 * @file BuiltinModules.cpp
 * @brief The hand-assembled modules of milestones (i)-(iii).
 *
 * Every emission is one instruction and one comment. The comments name the
 * opcode the way `spirv-dis` prints it, so the source and the disassembly can be
 * read side by side - that is the point of the exercise, not brevity.
 */
#include "BuiltinModules.hpp"
#include "ModuleWriter.hpp"

namespace {

/** @brief IEEE-754 bit pattern of 0.0f, as `OpConstant %float` wants it. */
constexpr Spirv::Word kFloatZero = 0x00000000u;
/** @brief IEEE-754 bit pattern of 0.5f. */
constexpr Spirv::Word kFloatHalf = 0x3F000000u;
/** @brief IEEE-754 bit pattern of 0.25f. */
constexpr Spirv::Word kFloatQuarter = 0x3E800000u;
/** @brief IEEE-754 bit pattern of 1.0f. */
constexpr Spirv::Word kFloatOne = 0x3F800000u;

}

namespace Spirv {

std::vector<std::uint32_t> minimalComputeModule()
{
	ModuleWriter writer;
	const Word entry = writer.allocateId();        // the function id, reused as the entry point
	const Word functionType = writer.allocateId(); // void (void)
	const Word voidType = writer.allocateId();
	const Word body = writer.allocateId();         // the function's first label

	// OpCapability Shader - the only capability a shader module needs.
	writer.op(spv::Op::OpCapability, {word(spv::Capability::Shader)});
	// OpMemoryModel Logical GLSL450 - logical addressing, GLSL memory semantics.
	writer.op(spv::Op::OpMemoryModel,
			{word(spv::AddressingModel::Logical), word(spv::MemoryModel::GLSL450)});
	// OpEntryPoint GLCompute %entry "main" - no interface variables, by design.
	writer.opWithName(spv::Op::OpEntryPoint, {word(spv::ExecutionModel::GLCompute)}, entry,
			"main");
	// OpExecutionMode %entry LocalSize 1 1 1 - a compute stage needs a workgroup size.
	writer.op(spv::Op::OpExecutionMode,
			{entry, word(spv::ExecutionMode::LocalSize), 1, 1, 1});
	// OpTypeVoid %void.
	writer.op(spv::Op::OpTypeVoid, {voidType});
	// OpTypeFunction %functionType %void - a function taking nothing.
	writer.op(spv::Op::OpTypeFunction, {functionType, voidType});
	// OpFunction %void %entry None %functionType.
	writer.op(spv::Op::OpFunction,
			{voidType, entry, word(spv::FunctionControlMask::MaskNone), functionType});
	// OpLabel %body - the entry block every function must start with.
	writer.op(spv::Op::OpLabel, {body});
	// OpReturn - nothing to compute, so the whole body is this.
	writer.op(spv::Op::OpReturn);
	// OpFunctionEnd.
	writer.op(spv::Op::OpFunctionEnd);
	return writer.finish();
}

std::vector<std::uint32_t> storageBufferVertexModule()
{
	ModuleWriter writer;

	// Ids. Allocation order means nothing; declaration order below does.
	const Word entry = writer.allocateId();
	const Word functionType = writer.allocateId();
	const Word voidType = writer.allocateId();
	const Word label = writer.allocateId();
	const Word floatType = writer.allocateId();
	const Word uintType = writer.allocateId();
	const Word intType = writer.allocateId();
	const Word vec2Type = writer.allocateId();
	const Word vec4Type = writer.allocateId();
	const Word arrayType = writer.allocateId();
	const Word blockType = writer.allocateId();
	const Word blockPointer = writer.allocateId();
	const Word elementPointer = writer.allocateId();
	const Word inputPointer = writer.allocateId();
	const Word outputPointer = writer.allocateId();
	const Word vertexBuffer = writer.allocateId();
	const Word vertexIndex = writer.allocateId();
	const Word position = writer.allocateId();
	const Word floatZero = writer.allocateId();
	const Word floatOne = writer.allocateId();
	const Word intZero = writer.allocateId();

	// ── Header ───────────────────────────────────────────────────────────────
	writer.op(spv::Op::OpCapability, {word(spv::Capability::Shader)});
	// OpExtension "SPV_KHR_storage_buffer_storage_class" - the StorageBuffer storage
	// class is only core from SPIR-V 1.3; in 1.0 (the tree's floor) it must be
	// declared, which is exactly what `naga` and Slang also emit. The alternative
	// spelling - `Uniform` + `BufferBlock` - is the pre-1.3 way and would work on
	// Vulkan 1.0 without the extension, but SPIRV-Cross treats both alike, so the
	// modern one is used here.
	writer.opLiteralString(spv::Op::OpExtension, "SPV_KHR_storage_buffer_storage_class");
	writer.op(spv::Op::OpMemoryModel,
			{word(spv::AddressingModel::Logical), word(spv::MemoryModel::GLSL450)});
	// OpEntryPoint Vertex %entry "main" %position %vertexIndex - the interface lists
	// the variables the stage reads or writes from outside.
	writer.opWithName(spv::Op::OpEntryPoint, {word(spv::ExecutionModel::Vertex)}, entry,
			"main", {position, vertexIndex});

	// ── Annotations ──────────────────────────────────────────────────────────
	// The buffer's struct is a Block, and its single member starts at byte 0.
	writer.op(spv::Op::OpDecorate, {blockType, word(spv::Decoration::Block)});
	writer.op(spv::Op::OpMemberDecorate, {blockType, 0, word(spv::Decoration::Offset), 0});
	// A runtime array carries the byte stride of one element; a vec2 is 8 bytes.
	writer.op(spv::Op::OpDecorate, {arrayType, word(spv::Decoration::ArrayStride), 8});
	// The descriptor identity: set 0, binding 0. This is the pair a
	// `Kld::PipelineBindingLayout` entry names, so no layer above the module ever
	// sees a `register`, a `layout(binding = ...)` or a `VkDescriptorSetLayoutBinding`.
	writer.op(spv::Op::OpDecorate, {vertexBuffer, word(spv::Decoration::DescriptorSet), 0});
	writer.op(spv::Op::OpDecorate, {vertexBuffer, word(spv::Decoration::Binding), 0});
	// Built-ins are addressed by decoration, never by name or location.
	writer.op(spv::Op::OpDecorate,
			{vertexIndex, word(spv::Decoration::BuiltIn), word(spv::BuiltIn::VertexIndex)});
	writer.op(spv::Op::OpDecorate,
			{position, word(spv::Decoration::BuiltIn), word(spv::BuiltIn::Position)});

	// ── Types ────────────────────────────────────────────────────────────────
	writer.op(spv::Op::OpTypeVoid, {voidType});                     // %void
	writer.op(spv::Op::OpTypeFunction, {functionType, voidType});   // %fn = void()
	writer.op(spv::Op::OpTypeFloat, {floatType, 32});               // %float
	writer.op(spv::Op::OpTypeInt, {uintType, 32, 0});               // %uint
	writer.op(spv::Op::OpTypeInt, {intType, 32, 1});                // %int
	writer.op(spv::Op::OpTypeVector, {vec2Type, floatType, 2});     // %vec2
	writer.op(spv::Op::OpTypeVector, {vec4Type, floatType, 4});     // %vec4
	writer.op(spv::Op::OpTypeRuntimeArray, {arrayType, vec2Type});  // %vec2[]
	writer.op(spv::Op::OpTypeStruct, {blockType, arrayType});       // %block = { %vec2[] }
	// A pointer's identity includes its storage class, which is why four are needed.
	writer.op(spv::Op::OpTypePointer,
			{blockPointer, word(spv::StorageClass::StorageBuffer), blockType});
	writer.op(spv::Op::OpTypePointer,
			{elementPointer, word(spv::StorageClass::StorageBuffer), vec2Type});
	writer.op(spv::Op::OpTypePointer, {inputPointer, word(spv::StorageClass::Input), uintType});
	writer.op(spv::Op::OpTypePointer,
			{outputPointer, word(spv::StorageClass::Output), vec4Type});

	// ── Constants ────────────────────────────────────────────────────────────
	writer.op(spv::Op::OpConstant, {floatType, floatZero, kFloatZero}); // 0.0
	writer.op(spv::Op::OpConstant, {floatType, floatOne, kFloatOne});   // 1.0
	writer.op(spv::Op::OpConstant, {intType, intZero, 0});              // int 0 (member index)

	// ── Global variables ─────────────────────────────────────────────────────
	writer.op(spv::Op::OpVariable,
			{blockPointer, vertexBuffer, word(spv::StorageClass::StorageBuffer)});
	writer.op(spv::Op::OpVariable, {inputPointer, vertexIndex, word(spv::StorageClass::Input)});
	writer.op(spv::Op::OpVariable, {outputPointer, position, word(spv::StorageClass::Output)});

	// ── Function body ────────────────────────────────────────────────────────
	const Word index = writer.allocateId();
	const Word element = writer.allocateId();
	const Word loaded = writer.allocateId();
	const Word clip = writer.allocateId();

	writer.op(spv::Op::OpFunction,
			{voidType, entry, word(spv::FunctionControlMask::MaskNone), functionType});
	writer.op(spv::Op::OpLabel, {label});
	// %index = OpLoad %uint %gl_VertexIndex - the vertex number the draw supplies.
	writer.op(spv::Op::OpLoad, {uintType, index, vertexIndex});
	// %element = OpAccessChain %elementPointer %vertexBuffer %int_0 %index - member 0,
	// element %index. This is the whole "vertex buffer" story for this milestone.
	writer.op(spv::Op::OpAccessChain, {elementPointer, element, vertexBuffer, intZero, index});
	// %loaded = OpLoad %vec2 %element.
	writer.op(spv::Op::OpLoad, {vec2Type, loaded, element});
	// %clip = OpCompositeConstruct %vec4 %loaded %float_0 %float_1 - z and w.
	writer.op(spv::Op::OpCompositeConstruct, {vec4Type, clip, loaded, floatZero, floatOne});
	// OpStore %gl_Position %clip - the one output this stage has.
	writer.op(spv::Op::OpStore, {position, clip});
	writer.op(spv::Op::OpReturn);
	writer.op(spv::Op::OpFunctionEnd);
	return writer.finish();
}

std::vector<std::uint32_t> constantColourFragmentModule()
{
	ModuleWriter writer;

	const Word entry = writer.allocateId();
	const Word functionType = writer.allocateId();
	const Word voidType = writer.allocateId();
	const Word label = writer.allocateId();
	const Word floatType = writer.allocateId();
	const Word vec4Type = writer.allocateId();
	const Word outputPointer = writer.allocateId();
	const Word colour = writer.allocateId();
	const Word red = writer.allocateId();
	const Word green = writer.allocateId();
	const Word blue = writer.allocateId();
	const Word alpha = writer.allocateId();
	const Word constant = writer.allocateId();

	writer.op(spv::Op::OpCapability, {word(spv::Capability::Shader)});
	writer.op(spv::Op::OpMemoryModel,
			{word(spv::AddressingModel::Logical), word(spv::MemoryModel::GLSL450)});
	// OpEntryPoint Fragment %entry "main" %colour.
	writer.opWithName(spv::Op::OpEntryPoint, {word(spv::ExecutionModel::Fragment)}, entry,
			"main", {colour});
	// OpExecutionMode %entry OriginUpperLeft - required of every fragment stage.
	writer.op(spv::Op::OpExecutionMode, {entry, word(spv::ExecutionMode::OriginUpperLeft)});
	// OpDecorate %colour Location 0 - the colour attachment the pipeline names.
	writer.op(spv::Op::OpDecorate, {colour, word(spv::Decoration::Location), 0});

	writer.op(spv::Op::OpTypeVoid, {voidType});
	writer.op(spv::Op::OpTypeFunction, {functionType, voidType});
	writer.op(spv::Op::OpTypeFloat, {floatType, 32});
	writer.op(spv::Op::OpTypeVector, {vec4Type, floatType, 4});
	writer.op(spv::Op::OpTypePointer, {outputPointer, word(spv::StorageClass::Output), vec4Type});

	writer.op(spv::Op::OpConstant, {floatType, red, kFloatOne});
	writer.op(spv::Op::OpConstant, {floatType, green, kFloatHalf});
	writer.op(spv::Op::OpConstant, {floatType, blue, kFloatQuarter});
	writer.op(spv::Op::OpConstant, {floatType, alpha, kFloatOne});
	// OpConstantComposite %vec4 %red %green %blue %alpha - the colour, assembled once.
	writer.op(spv::Op::OpConstantComposite, {vec4Type, constant, red, green, blue, alpha});

	writer.op(spv::Op::OpVariable, {outputPointer, colour, word(spv::StorageClass::Output)});

	writer.op(spv::Op::OpFunction,
			{voidType, entry, word(spv::FunctionControlMask::MaskNone), functionType});
	writer.op(spv::Op::OpLabel, {label});
	// OpStore %colour %constant.
	writer.op(spv::Op::OpStore, {colour, constant});
	writer.op(spv::Op::OpReturn);
	writer.op(spv::Op::OpFunctionEnd);
	return writer.finish();
}

}
