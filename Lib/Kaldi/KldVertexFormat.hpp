#ifndef KLDVERTEXFORMAT_HPP
#define KLDVERTEXFORMAT_HPP
/**
 * @file KldVertexFormat.hpp
 * @brief Declares portable vertex attribute and vertex-buffer layout metadata.
 *
 * Kaldi backends translate these compact format descriptors into API-specific
 * declarations such as DXGI_FORMAT, VkFormat, or OpenGL vertex attribute state.
 */
/**
 * @file KldVertexFormat.hpp
 * @brief Declares the KldVertexFormat API in the Kaldi module.
 *
 * This header is part of the public declaration surface for Kaldi.
 * It exposes types, functions, constants, and helpers used by clients
 * and backend implementations that include this module.
 */
#include <cstdint>
#include <string>
#include <string_view>
#include <span>

#if defined (_MSC_VER)
#define STD140 __declspec(align(16))
#elif defined(__GNUC__) || defined(__clang__)
#define STD140 __attribute__((aligned(16)))
#else
#define STD140
#endif

// __declspec(align(16)) - MVC
// __attribute__((aligned(16))) - GCC

namespace Kld {


/** @brief Packed primitive scalar type, vector width, and normalization flag. */
enum PrimitiveType : uint8_t {
	// Basics
	INVALID = 0x00,
	SIZE_1 = 0x01,
	SIZE_2 = 0x02,
	SIZE_3 = 0x03,
	SIZE_4 = 0x04,
	SIZE_MASK = 0x07,
	TYPE_HALF_FLOAT = 0x08, // 16-bit half-float
	TYPE_FLOAT = 0x10,		// 32-bit float
	TYPE_DOUBLE = 0x18,		// 64-bit double
	TYPE_UBYTE = 0x20,		// 8-bit unsigned integer
	TYPE_SBYTE = 0x28,		// 8-bit signed integer
	TYPE_USHORT = 0x30,		// 16-bit unsigned integer
	TYPE_SSHORT = 0x38,		// 16-bit signed integer
	TYPE_UINT = 0x40,		// 32-bit unsigned integer
	TYPE_SINT = 0x48,		// 32-bit signed integer
	TYPE_MASK = 0x78,
	IS_NORMALIZED = 0x80, // Only relevant for integers - ignored for floats
	// Floats
	F32x1 = ( SIZE_1 | TYPE_FLOAT ),
	F32x2 = ( SIZE_2 | TYPE_FLOAT ),
	F32x3 = ( SIZE_3 | TYPE_FLOAT ),
	F32x4 = ( SIZE_4 | TYPE_FLOAT ),
	F1x16 = ( SIZE_1 | TYPE_HALF_FLOAT ),
	F2x16 = ( SIZE_2 | TYPE_HALF_FLOAT ),
	F3x16 = ( SIZE_3 | TYPE_HALF_FLOAT ),
	F4x16 = ( SIZE_4 | TYPE_HALF_FLOAT ),
	F1x64 = ( SIZE_1 | TYPE_DOUBLE ),
	F2x64 = ( SIZE_2 | TYPE_DOUBLE ),
	F3x64 = ( SIZE_3 | TYPE_DOUBLE ),
	F4x64 = ( SIZE_4 | TYPE_DOUBLE ),
	// Non-normalized integers
	U8x1 = ( SIZE_1 | TYPE_UBYTE ),
	U8x2 = ( SIZE_2 | TYPE_UBYTE ),
	U8x3 = ( SIZE_3 | TYPE_UBYTE ),
	U8x4 = ( SIZE_4 | TYPE_UBYTE ),
	S8x1 = ( SIZE_1 | TYPE_SBYTE ),
	S8x2 = ( SIZE_2 | TYPE_SBYTE ),
	S8x3 = ( SIZE_3 | TYPE_SBYTE ),
	S8x4 = ( SIZE_4 | TYPE_SBYTE ),
	U16x1 = ( SIZE_1 | TYPE_USHORT ),
	U16x2 = ( SIZE_2 | TYPE_USHORT ),
	U16x3 = ( SIZE_3 | TYPE_USHORT ),
	U16x4 = ( SIZE_4 | TYPE_USHORT ),
	S16x1 = ( SIZE_1 | TYPE_SSHORT ),
	S16x2 = ( SIZE_2 | TYPE_SSHORT ),
	S16x3 = ( SIZE_3 | TYPE_SSHORT ),
	S16x4 = ( SIZE_4 | TYPE_SSHORT ),
	U32x1 = ( SIZE_1 | TYPE_UINT ),
	U32x2 = ( SIZE_2 | TYPE_UINT ),
	U32x3 = ( SIZE_3 | TYPE_UINT ),
	U32x4 = ( SIZE_4 | TYPE_UINT ),
	S32x1 = ( SIZE_1 | TYPE_SINT ),
	S32x2 = ( SIZE_2 | TYPE_SINT ),
	S32x3 = ( SIZE_3 | TYPE_SINT ),
	S32x4 = ( SIZE_4 | TYPE_SINT ),
	// Normalized integers
	UN8x1 = ( SIZE_1 | TYPE_UBYTE | IS_NORMALIZED ),
	UN8x2 = ( SIZE_2 | TYPE_UBYTE | IS_NORMALIZED ),
	UN8x3 = ( SIZE_3 | TYPE_UBYTE | IS_NORMALIZED ),
	UN8x4 = ( SIZE_4 | TYPE_UBYTE | IS_NORMALIZED ),
	SN8x1 = ( SIZE_1 | TYPE_SBYTE | IS_NORMALIZED ),
	SN8x2 = ( SIZE_2 | TYPE_SBYTE | IS_NORMALIZED ),
	SN8x3 = ( SIZE_3 | TYPE_SBYTE | IS_NORMALIZED ),
	SN8x4 = ( SIZE_4 | TYPE_SBYTE | IS_NORMALIZED ),
	UN16x1 = ( SIZE_1 | TYPE_USHORT | IS_NORMALIZED ),
	UN16x2 = ( SIZE_2 | TYPE_USHORT | IS_NORMALIZED ),
	UN16x3 = ( SIZE_3 | TYPE_USHORT | IS_NORMALIZED ),
	UN16x4 = ( SIZE_4 | TYPE_USHORT | IS_NORMALIZED ),
	SN16x1 = ( SIZE_1 | TYPE_SSHORT | IS_NORMALIZED ),
	SN16x2 = ( SIZE_2 | TYPE_SSHORT | IS_NORMALIZED ),
	SN16x3 = ( SIZE_3 | TYPE_SSHORT | IS_NORMALIZED ),
	SN16x4 = ( SIZE_4 | TYPE_SSHORT | IS_NORMALIZED ),
	UN32x1 = ( SIZE_1 | TYPE_UINT | IS_NORMALIZED ),
	UN32x2 = ( SIZE_2 | TYPE_UINT | IS_NORMALIZED ),
	UN32x3 = ( SIZE_3 | TYPE_UINT | IS_NORMALIZED ),
	UN32x4 = ( SIZE_4 | TYPE_UINT | IS_NORMALIZED ),
	SN32x1 = ( SIZE_1 | TYPE_SINT | IS_NORMALIZED ),
	SN32x2 = ( SIZE_2 | TYPE_SINT | IS_NORMALIZED ),
	SN32x3 = ( SIZE_3 | TYPE_SINT | IS_NORMALIZED ),
	SN32x4 = ( SIZE_4 | TYPE_SINT | IS_NORMALIZED )
};

/**
 * @brief Whether an attribute advances once per vertex or once per instance.
 *
 * `Instance` attributes read from the per-instance stream (vertex binding 1) and advance by the
 * stride of one instance record instead of one vertex; the draw's `instanceCount` and
 * `firstInstance` (`OpDrawTrianglesInstanced` / `OpDrawIndexedTrianglesInstanced`) drive them.
 * The step rate is always 1 - the only rate Vulkan, Direct3D and the GL family express the same
 * way (`VkVertexInputBindingDescription::inputRate` has no rate field). The field is additive and
 * available on every HAL version: a descriptor whose attributes are all `Vertex` behaves exactly
 * as before, and no backend gates it on a capability or version query.
 */
enum class VertexStepMode : uint8_t {
	Vertex,   ///< One element per vertex, read from the stream bound at vertex binding 0.
	Instance, ///< One element per instance, read from the stream bound at vertex binding 1.
};

/** @brief Describes one vertex attribute within a vertex buffer binding. */
struct AttributeDescriptor {
	/** @brief API-facing semantic name, primarily relevant to Direct3D input layouts. */
	std::string_view SemanticName;
	/** @brief Semantic index paired with @ref SemanticName for APIs that use semantic slots. */
	unsigned SemanticIndex;
	/** @brief Portable element format translated to each backend's native vertex format. */
	PrimitiveType type;
	/** @brief Byte offset of the attribute inside one vertex (or one instance record). */
	uintptr_t offset;
	/** @brief Per-vertex or per-instance stepping; defaults to per-vertex. */
	VertexStepMode step = VertexStepMode::Vertex;
};
/**
 * @brief Describes the strides and attributes for one vertex buffer layout.
 *
 * VertexDescriptor instances are intended to be long-lived, often static,
 * because command payloads store raw pointers to them until backend submission.
 *
 * The descriptor models two streams: the per-vertex stream bound at vertex binding 0 with
 * @ref stride, and - when any attribute carries `step == VertexStepMode::Instance` - the
 * per-instance stream bound at vertex binding 1 with @ref instanceStride. Bind the instance
 * stream with `OpBindVertexBuffer{ binding = 1, instanceDivisor = 1 }`; Direct3D takes the stride
 * from that command as well, while Vulkan bakes the binding description into the pipeline object
 * at creation, which is why @ref instanceStride is part of the descriptor.
 */
struct VertexDescriptor {
	/** @brief Byte size of one complete vertex (vertex binding 0). */
	size_t stride;
	/** @brief Externally owned span of attribute descriptors, in location order. */
	std::span<const AttributeDescriptor> descriptors;
	/** @brief Byte size of one instance record (vertex binding 1); `0` when there is no instance stream. */
	size_t instanceStride = 0;
};

}
#endif // KLDVERTEXFORMAT_HPP
