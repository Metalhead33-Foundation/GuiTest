/**
 * @file GlSpirvShader.cpp
 * @brief Implements the SPIR-V -> GLSL translation declared in GlSpirvShader.hpp.
 *
 * The implementation is a cleaned-up version of the legacy `GlPipeline` helper:
 * the descriptor-set/binding "decoration stripping" hack is gone (SPIRV-Cross
 * drops Vulkan-only decorations on its own once `vulkan_semantics` is off), the
 * combined image sampler names are kept, and the output is a plain
 * `std::string` so callers can hand it straight to `glShaderSource()`.
 */
#include "GlSpirvShader.hpp"
#include <spirv_cross/spirv_glsl.hpp>
#include <spirv/unified1/spirv.hpp> // spv::Decoration*
#include <algorithm>
#include <stdexcept>
#include <unordered_set>

namespace KALDIGL_NS {

namespace {

/** @brief SPIR-V magic number from the Khronos specification. */
constexpr uint32_t spirvMagic = 0x07230203u;

/** @brief Number of words in the SPIR-V module header. */
constexpr std::size_t spirvHeaderWords = 5;

/** @brief Validates the module header before SPIRV-Cross sees the words. */
void validateSpirv(std::span<const uint32_t> spirv)
{
	if (!isSpirvBinary(spirv)) {
		throw std::invalid_argument("GlSpirvShader: shader binary is not a SPIR-V module");
	}
}

/** @brief Applies the portable subset of `GlslOptions` to a SPIRV-Cross compiler. */
void applyOptions(spirv_cross::CompilerGLSL& glsl, const GlslOptions& options)
{
	spirv_cross::CompilerGLSL::Options glslOptions;
	glslOptions.version = options.version;
	glslOptions.es = options.es;
	// Only apply the [0, 1] -> [-1, 1] depth fixup when the stage actually writes gl_Position.
	// Tessellation pass-through vertex shaders and hull (tess-control) shaders do not declare
	// gl_Position, and SPIRV-Cross otherwise emits an undeclared assignment to gl_Position.
	bool writesPosition = false;
	if (options.fixupClipspace
		&& glsl.get_execution_model() != spv::ExecutionModelTessellationControl) {
		glsl.update_active_builtins();
		writesPosition = glsl.has_active_builtin(spv::BuiltInPosition, spv::StorageClassOutput);
	}
	glslOptions.vertex.fixup_clipspace = options.fixupClipspace && writesPosition;
	glslOptions.vulkan_semantics = options.vulkanSemantics;
	glslOptions.fragment.default_float_precision = options.fragmentFloatPrecision;
	glslOptions.fragment.default_int_precision = options.fragmentIntPrecision;
	glsl.set_common_options(glslOptions);
}

/** @brief Compiles validated SPIR-V words into GLSL text. */
std::string compileGlsl(std::span<const uint32_t> spirv, const GlslOptions& options)
{
	spirv_cross::CompilerGLSL glsl(spirv.data(), spirv.size());
	applyOptions(glsl, options);

	// Desktop GL and GLSL ES both sample through a single combined sampler object,
	// so every (image, sampler) pair Vulkan keeps apart has to be merged here.
	//
	// An image *query* (`textureSize`, which HLSL's `Texture3D.GetDimensions` becomes) is not a
	// sample: SPIRV-Cross needs a dummy sampler for it, and the call has to come before the merge
	// or it reports "texelFetch without sampler was found". Without this, a shader that reads a
	// mip count or a texture size fails to translate on GL/GLES only, while Vulkan and D3D - which
	// keep images and samplers apart - accept it.
	glsl.build_dummy_sampler_for_combined_images();
	glsl.build_combined_image_samplers();
	for (const spirv_cross::CombinedImageSampler& remap : glsl.get_combined_image_samplers()) {
		glsl.set_name(remap.combined_id, glsl.get_name(remap.image_id));
		// SPIRV-Cross numbers the merged variables in the order it *discovers* them and forgets the
		// binding the shader declared. OpenGL has no descriptor sets, so a binding number is a
		// texture unit: keeping the author's number is what makes a shader with two textures
		// deterministic. Without this, `t0` and `t1` can come out as units 1 and 0 because the
		// optimizer emitted them in the other order - which draws the wrong texture and looks like
		// a binding bug in the caller.
		const std::uint32_t binding = glsl.get_decoration(remap.image_id, spv::DecorationBinding);
		glsl.set_decoration(remap.combined_id, spv::DecorationBinding, binding);
		glsl.set_decoration(remap.combined_id, spv::DecorationDescriptorSet, 0u);
	}

	return glsl.compile();
}

} // namespace

GlslOptions defaultGlslOptions() noexcept
{
	GlslOptions options;
#if KALDIGL_IS_GLES
	options.version = 320;
	options.es = true;
	// GLSL ES has no default precision for fragment-stage floats or ints.
	options.fragmentFloatPrecision = spirv_cross::CompilerGLSL::Options::Mediump;
	options.fragmentIntPrecision = spirv_cross::CompilerGLSL::Options::Mediump;
#else
	options.version = 430;
	options.es = false;
	options.fragmentFloatPrecision = spirv_cross::CompilerGLSL::Options::Highp;
	options.fragmentIntPrecision = spirv_cross::CompilerGLSL::Options::Highp;
#endif
	return options;
}

bool isSpirvBinary(std::span<const uint32_t> spirv) noexcept
{
	return spirv.size() >= spirvHeaderWords && spirv[0] == spirvMagic;
}

std::vector<GlSamplerUnit> spirvSamplerUnits(std::span<const uint32_t> spirv)
{
	if (!isSpirvBinary(spirv)) {
		throw std::invalid_argument("GlSpirvShader: shader binary is not a SPIR-V module");
	}
	spirv_cross::CompilerGLSL glsl(spirv.data(), spirv.size());
	// Remember the real sampler variables before the dummy ones are added for image-only
	// fetches; a dummy has no user state and must not produce a glBindSampler call.
	std::unordered_set<std::uint32_t> realSamplers;
	for (const spirv_cross::Resource& sampler : glsl.get_shader_resources().separate_samplers) {
		realSamplers.insert(sampler.id);
	}
	glsl.build_dummy_sampler_for_combined_images();
	glsl.build_combined_image_samplers();
	std::vector<GlSamplerUnit> result;
	for (const spirv_cross::CombinedImageSampler& remap : glsl.get_combined_image_samplers()) {
		if (realSamplers.find(remap.sampler_id) == realSamplers.end()) {
			continue;
		}
		GlSamplerUnit unit;
		unit.samplerBinding = glsl.get_decoration(remap.sampler_id, spv::DecorationBinding);
		unit.textureUnit = glsl.get_decoration(remap.image_id, spv::DecorationBinding);
		result.push_back(unit);
	}
	std::sort(result.begin(), result.end(), [](const GlSamplerUnit& left, const GlSamplerUnit& right) {
		if (left.samplerBinding != right.samplerBinding) {
			return left.samplerBinding < right.samplerBinding;
		}
		return left.textureUnit < right.textureUnit;
	});
	result.erase(std::unique(result.begin(), result.end(), [](const GlSamplerUnit& left,
								 const GlSamplerUnit& right) {
			     return left.samplerBinding == right.samplerBinding
				    && left.textureUnit == right.textureUnit;
		     }),
		result.end());
	return result;
}

std::vector<GlSamplerUnit> spirvSamplerUnits(const Kld::ShaderBinaryDescriptor& binary)
{
	if (binary.spirv == nullptr) {
		throw std::invalid_argument("GlSpirvShader: shader binary descriptor has no SPIR-V words");
	}
	return spirvSamplerUnits(std::span<const uint32_t>(binary.spirv, binary.wordCount));
}

std::string spirvToGlsl(std::span<const uint32_t> spirv, const GlslOptions& options)
{
	return spirvToGlsl(spirv, options, GlslCacheCallbacks{ nullptr, nullptr, nullptr });
}

bool spirvUsesSampleVariables(std::span<const uint32_t> spirv)
{
	validateSpirv(spirv);
	spirv_cross::CompilerGLSL glsl(spirv.data(), spirv.size());
	glsl.update_active_builtins();
	const auto active = [&glsl](spv::BuiltIn builtin) {
		return glsl.has_active_builtin(builtin, spv::StorageClassInput)
			|| glsl.has_active_builtin(builtin, spv::StorageClassOutput);
	};
	return active(spv::BuiltInSampleId) || active(spv::BuiltInSamplePosition)
		|| active(spv::BuiltInSampleMask);
}

bool spirvUsesSampleVariables(const Kld::ShaderBinaryDescriptor& binary)
{
	if (binary.spirv == nullptr || binary.wordCount == 0) {
		return false;
	}
	return spirvUsesSampleVariables(std::span<const uint32_t>(binary.spirv, binary.wordCount));
}

std::string spirvToGlsl(std::span<const uint32_t> spirv, const GlslOptions& options, const GlslCacheCallbacks& cache)
{
	validateSpirv(spirv);
	if (cache.load != nullptr) {
		std::string cached;
		if (cache.load(cache.userData, spirv, cached)) {
			return cached;
		}
	}
	std::string source = compileGlsl(spirv, options);
	if (cache.store != nullptr) {
		cache.store(cache.userData, spirv, source);
	}
	return source;
}

std::string spirvToGlsl(const Kld::ShaderBinaryDescriptor& binary, const GlslOptions& options)
{
	return spirvToGlsl(binary, options, GlslCacheCallbacks{ nullptr, nullptr, nullptr });
}

std::string spirvToGlsl(const Kld::ShaderBinaryDescriptor& binary, const GlslOptions& options, const GlslCacheCallbacks& cache)
{
	if (binary.spirv == nullptr) {
		throw std::invalid_argument("GlSpirvShader: shader binary descriptor has no SPIR-V words");
	}
	return spirvToGlsl(std::span<const uint32_t>(binary.spirv, binary.wordCount), options, cache);
}

} // namespace KALDIGL_NS
