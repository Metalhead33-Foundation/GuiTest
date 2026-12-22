#ifndef KALDID3D11UTIL_HPP
#define KALDID3D11UTIL_HPP
/**
 * @file D3D11Util.hpp
 * @brief Direct3D 11 specific glue: input layouts, map modes and texture uploads.
 *
 * The DXGI *format* tables live in `KaldiD3DCommon/D3DUtil.hpp` because D3D11 and
 * D3D12 share them; this header contains only the parts that depend on the D3D11
 * API surface itself (`D3D11_INPUT_ELEMENT_DESC`, `D3D11_MAP`,
 * `D3D11_SUBRESOURCE_DATA`).
 *
 * @note The consuming `.pro` compiles this translation unit inside a `win32` scope for
 * shipping; on Linux it is compiled and exercised through DXVK Native as documented in
 * `docs/graphics/DIRECT3D_NATIVE.md`.
 */
#if __has_include(<d3d11.h>)
#include <d3d11.h>
#else
#error "KaldiD3D11 needs <d3d11.h> from extern/directx-headers (or the Windows SDK)."
#endif
#include "D3DUtil.hpp"
#include <Kaldi/KaldiOperation.hpp>
#include <Kaldi/KldVertexFormat.hpp>
#include <Euphemy/Media/Image/EuphImageDecodeTarget.hpp>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace D3D11 {

#ifndef D3D11_1_BLEND_OP_AND
/**
 * @brief The 11.1 logical blend operations, which the vendored headers omit entirely.
 *
 * `D3D11_1_BLEND_OP` continues the `D3D11_BLEND_OP` enumeration: 1-5 are the arithmetic
 * operations, 6 is `INVERT`, and 7-12 are the bitwise ones used by
 * `Kld::OpSetBlendState::logicalOpEnabled`. Only a 11.1 device accepts them, which the executor
 * checks before writing one.
 */
#define D3D11_1_BLEND_OP_INVERT static_cast<D3D11_BLEND_OP>(6)
#define D3D11_1_BLEND_OP_AND static_cast<D3D11_BLEND_OP>(7)
#define D3D11_1_BLEND_OP_OR static_cast<D3D11_BLEND_OP>(8)
#define D3D11_1_BLEND_OP_XOR static_cast<D3D11_BLEND_OP>(9)
#define D3D11_1_BLEND_OP_NAND static_cast<D3D11_BLEND_OP>(10)
#define D3D11_1_BLEND_OP_NOR static_cast<D3D11_BLEND_OP>(11)
#define D3D11_1_BLEND_OP_EQUIV static_cast<D3D11_BLEND_OP>(12)
#endif

/**
 * @brief Owns the semantic-name storage that backs a `D3D11_INPUT_ELEMENT_DESC` array.
 *
 * `D3D11_INPUT_ELEMENT_DESC::SemanticName` is a `const char*`, while
 * `Kld::AttributeDescriptor::SemanticName` is a `std::string_view` that is not
 * guaranteed to be null-terminated. The layout therefore keeps owning
 * `std::string` copies and hands out views into them.
 *
 * @warning Copying is disabled on purpose: a copy would leave the copied
 * elements pointing at the source layout's strings. Moving is safe because
 * both vectors are moved without reallocating their elements.
 */
class InputLayout {
public:
	/** @brief Creates an empty layout. */
	InputLayout() = default;
	InputLayout(const InputLayout&) = delete;
	InputLayout& operator=(const InputLayout&) = delete;
	InputLayout(InputLayout&&) noexcept = default;
	InputLayout& operator=(InputLayout&&) noexcept = default;

	/** @brief The input elements, ready for `ID3D11Device::CreateInputLayout`. */
	std::span<const D3D11_INPUT_ELEMENT_DESC> elements() const noexcept { return elements_; }

private:
	friend InputLayout makeInputLayout(const Kld::VertexDescriptor&, const char*);
	std::vector<std::string> semantics_;
	std::vector<D3D11_INPUT_ELEMENT_DESC> elements_;
};

/**
 * @brief Builds a D3D11 input layout from a Kaldi vertex descriptor.
 *
 * Attributes are placed in input slot 0 with `D3D11_INPUT_PER_VERTEX_DATA`; an attribute with
 * `Kld::VertexStepMode::Instance` goes to input slot 1 with `D3D11_INPUT_PER_INSTANCE_DATA` and
 * `InstanceDataStepRate = 1` (the per-instance stream is bound at vertex binding 1).
 * The semantic name comes from `Kld::AttributeDescriptor::SemanticName`; when it
 * is empty (a GL/Vulkan-style location-only descriptor) @p fallbackSemantic is
 * used with the attribute index as semantic index.
 *
 * Every attribute whose `Kld::PrimitiveType` has no DXGI equivalent (three
 * component 8/16-bit formats, 64-bit components, ...) yields
 * `DXGI_FORMAT_UNKNOWN`, which D3D11 rejects at pipeline creation time - check
 * the formats with `D3D::translateToDxgiFormat()` first if you need a nicer error.
 */
InputLayout makeInputLayout(const Kld::VertexDescriptor& descriptor, const char* fallbackSemantic = "TEXCOORD");

/** @brief Translates a Kaldi buffer mapping mode into a `D3D11_MAP`. */
D3D11_MAP toD3D11Map(Kld::BufferMapAccess access) noexcept;

/** @brief Geometry bookkeeping produced while building subresource data. */
struct TextureUploadInfo {
	/** @brief Width of mip level 0. */
	unsigned width = 0;
	/** @brief Height of mip level 0 (1 for 1D textures). */
	unsigned height = 0;
	/** @brief Depth, array layer or face count. */
	unsigned depth = 0;
	/** @brief Number of `D3D11_SUBRESOURCE_DATA` entries produced. */
	uint8_t levels = 0;
};

/**
 * @brief Builds `D3D11_SUBRESOURCE_DATA` entries from the frames of a decode target.
 *
 * The returned entries point directly into the frames of @p source, so they stay
 * valid only as long as @p source does. `SysMemPitch` is taken from each frame's
 * stride, `SysMemSlicePitch` from the frame's total size.
 */
std::vector<D3D11_SUBRESOURCE_DATA> makeSubresources(const Euph::Media::Image::DecodeTarget& source, TextureUploadInfo& info);

}

#endif // KALDID3D11UTIL_HPP
