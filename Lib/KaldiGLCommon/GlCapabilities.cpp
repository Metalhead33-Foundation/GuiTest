/**
 * @file GlCapabilities.cpp
 * @brief Implements GlCapabilities.hpp.
 *
 * This unit is compiled twice - once for desktop OpenGL, once for OpenGL ES -
 * with `KALDIGL_IS_GLES` selecting the few places where the two dialects disagree
 * on which query is valid (1D textures, vertex attribute bindings, compute and
 * indirect-draw version gates, debug-label extensions).
 */
#include "GlCapabilities.hpp"
#if KALDIGL_IS_GLES
#include <glad/gles2.h>
#else
#include <glad/gl.h>
#endif
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace KALDIGL_NS {

namespace {

/** @brief Reads one integer limit; a failed query yields @c 0. */
GLint queryInteger(GLenum name) noexcept
{
	GLint value = 0;
	glGetIntegerv(name, &value);
	return value;
}

/** @brief Scans the indexed extension list of the current context. */
bool extensionInList(std::string_view extension) noexcept
{
	GLint count = 0;
	glGetIntegerv(GL_NUM_EXTENSIONS, &count);
	if (count <= 0) {
		return false;
	}
	for (GLint index = 0; index < count; ++index) {
		const char* name = reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS, static_cast<GLuint>(index)));
		if (name != nullptr && extension == name) {
			return true;
		}
	}
	return false;
}

/** @brief Splits the legacy space-separated `GL_EXTENSIONS` string. */
bool extensionInString(std::string_view extension) noexcept
{
	const char* extensions = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
	if (extensions == nullptr) {
		return false;
	}
	std::string_view remaining(extensions);
	while (!remaining.empty()) {
		const std::size_t separator = remaining.find(' ');
		if (remaining.substr(0, separator) == extension) {
			return true;
		}
		if (separator == std::string_view::npos) {
			break;
		}
		remaining.remove_prefix(separator + 1);
	}
	return false;
}

/**
 * @brief True when the context exposes at least one block-compression family GlUtil can upload.
 *
 * The probe answers "can this context take compressed uploads at all", not "can it take every
 * format in Euphemy's block table": each family has its own extension history, and a caller that
 * has a specific format in hand asks `translateToInternalFormat` whether it is non-zero. The
 * families are listed in descending order of coverage:
 *
 * - BPTC (BC1-BC7) - desktop GL 4.2 core, `GL_ARB_texture_compression_bptc` before that;
 * - ETC2/EAC - desktop GL 4.3 core, mandatory in OpenGL ES 3.0;
 * - S3TC (BC1-BC3) - the oldest family, and the only one GLES needs an extension for;
 * - ASTC - `GL_KHR_texture_compression_astc_ldr` on desktop, core in ES 3.2.
 */
bool supportsBlockCompression() noexcept
{
	return hasGlExtension("GL_ARB_texture_compression_bptc")
		|| hasGlExtension("GL_ARB_ES3_compatibility")
		|| hasGlExtension("GL_EXT_texture_compression_s3tc")
		|| hasGlExtension("GL_EXT_texture_compression_dxt1")
		|| hasGlExtension("GL_ANGLE_texture_compression_dxt3")
		|| hasGlExtension("GL_ANGLE_texture_compression_dxt5")
		|| hasGlExtension("GL_OES_compressed_ETC2_RGB8_texture")
		|| hasGlExtension("GL_KHR_texture_compression_astc_ldr");
}

} // namespace

GlVersion queryGlVersion() noexcept
{
	GlVersion version;
	if (glGetString == nullptr) {
		return version;
	}
	const char* text = reinterpret_cast<const char*>(glGetString(GL_VERSION));
	if (text == nullptr) {
		return version;
	}
	constexpr const char esPrefix[] = "OpenGL ES ";
	if (std::strncmp(text, esPrefix, sizeof(esPrefix) - 1) == 0) {
		text += sizeof(esPrefix) - 1;
	}
	if (std::sscanf(text, "%d.%d", &version.major, &version.minor) != 2) {
		version.major = 0;
		version.minor = 0;
	}
	return version;
}

bool hasGlExtension(std::string_view extension) noexcept
{
	if (extension.empty() || glGetIntegerv == nullptr || glGetString == nullptr) {
		return false;
	}
	if (glGetStringi != nullptr) {
		GLint count = 0;
		glGetIntegerv(GL_NUM_EXTENSIONS, &count);
		if (count > 0) {
			return extensionInList(extension);
		}
	}
	return extensionInString(extension);
}

Kld::HalCapabilities probeCapabilities() noexcept
{
	if (glGetIntegerv == nullptr || glGetString == nullptr) {
		return Kld::halCapabilitiesNone();
	}
	const GlVersion version = queryGlVersion();
	if (!version.valid()) {
		// No current context: glGetString(GL_VERSION) returned null.
		return Kld::halCapabilitiesNone();
	}

	Kld::HalCapabilities capabilities = Kld::halCapabilitiesNone();

	const GLint maxTextureSize = queryInteger(GL_MAX_TEXTURE_SIZE);
	capabilities.maxTexture2DSize = static_cast<std::uint32_t>(maxTextureSize);
	capabilities.maxTexture3DSize = static_cast<std::uint32_t>(queryInteger(GL_MAX_3D_TEXTURE_SIZE));
	capabilities.maxTextureArrayLayers = static_cast<std::uint32_t>(queryInteger(GL_MAX_ARRAY_TEXTURE_LAYERS));
	capabilities.maxCubeMapSize = static_cast<std::uint32_t>(queryInteger(GL_MAX_CUBE_MAP_TEXTURE_SIZE));
	capabilities.maxSamples = static_cast<std::uint32_t>(queryInteger(GL_MAX_SAMPLES));
	capabilities.maxColorAttachments = static_cast<std::uint32_t>(queryInteger(GL_MAX_COLOR_ATTACHMENTS));
	capabilities.maxVertexAttributes = static_cast<std::uint32_t>(queryInteger(GL_MAX_VERTEX_ATTRIBS));
	// GL binds sampler objects to texture units, so the texture-unit count is
	// also the maximum number of distinct sampler bindings.
	const GLint textureUnits = queryInteger(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS);
	capabilities.maxSampledTextureBindings = static_cast<std::uint32_t>(textureUnits);
	capabilities.maxSamplerBindings = static_cast<std::uint32_t>(textureUnits);
	capabilities.maxUniformBufferBindings = static_cast<std::uint32_t>(queryInteger(GL_MAX_UNIFORM_BUFFER_BINDINGS));
	capabilities.maxFramesInFlight = Kld::kDefaultMaxFramesInFlight;
	capabilities.supportsReadback = true;

#if KALDIGL_IS_GLES
	const bool computeSupported = glVersionAtLeast(version, 3, 1);
	// OpenGL ES has no 1D texture targets at any version.
	capabilities.maxTexture1DSize = 0;
	// Vertex attribute bindings are an ES 3.2 feature; earlier contexts can only
	// bind one vertex buffer at a time.
	capabilities.maxVertexBuffers = glVersionAtLeast(version, 3, 2)
		? static_cast<std::uint32_t>(queryInteger(GL_MAX_VERTEX_ATTRIB_BINDINGS))
		: 1u;
	capabilities.supportsQueries = glVersionAtLeast(version, 3, 0);
	capabilities.supportsMultisampleResolve = glVersionAtLeast(version, 3, 0);
	capabilities.supportsIndirectDraw = glVersionAtLeast(version, 3, 1);
	capabilities.supportsDebugLabels = hasGlExtension("GL_KHR_debug");
	// Compressed families, by extension: a driver that recognises an enum cannot necessarily
	// sample it, so every bit is gated on the extension that guarantees decoding.
	uint32_t compressed = Kld::CompressedNone;
	if (hasGlExtension("GL_EXT_texture_compression_s3tc")
	    || hasGlExtension("GL_ARB_texture_compression")) {
		compressed |= static_cast<uint32_t>(Kld::CompressedBC);
	}
	if (hasGlExtension("GL_ARB_ES3_compatibility")
	    || hasGlExtension("GL_OES_compressed_ETC2_RGB8_texture")) {
		compressed |= static_cast<uint32_t>(Kld::CompressedETC);
	}
	if (hasGlExtension("GL_KHR_texture_compression_astc_ldr")) {
		compressed |= static_cast<uint32_t>(Kld::CompressedASTC);
	}
	if (hasGlExtension("GL_IMG_texture_compression_pvrtc")) {
		compressed |= static_cast<uint32_t>(Kld::CompressedPVRTC);
	}
	capabilities.compressedFormats = compressed;
#else
	const bool computeSupported = glVersionAtLeast(version, 4, 3);
	// The desktop 1D texture limit is shared with GL_MAX_TEXTURE_SIZE.
	capabilities.maxTexture1DSize = static_cast<std::uint32_t>(maxTextureSize);
	capabilities.maxVertexBuffers = static_cast<std::uint32_t>(queryInteger(GL_MAX_VERTEX_ATTRIB_BINDINGS));
	capabilities.supportsQueries = glVersionAtLeast(version, 3, 3);
	capabilities.supportsMultisampleResolve = glVersionAtLeast(version, 3, 0);
	capabilities.supportsIndirectDraw = glVersionAtLeast(version, 4, 0);
	// glPushDebugGroup/glPopDebugGroup are core since 4.3; KHR_debug covers
	// drivers that expose the extension on an older context.
	capabilities.supportsDebugLabels = computeSupported || hasGlExtension("GL_KHR_debug");
	// The same family report as the other branch: this path is what OpenGL ES and pre-4.3 desktop
	// GL take, and on ES the families are the whole story - BC is often absent and ETC2/ASTC carry
	// the texture budget.
	uint32_t compressed = Kld::CompressedNone;
	if (hasGlExtension("GL_EXT_texture_compression_s3tc")
	    || hasGlExtension("GL_ARB_texture_compression")) {
		compressed |= static_cast<uint32_t>(Kld::CompressedBC);
	}
	if (hasGlExtension("GL_ARB_ES3_compatibility")
	    || hasGlExtension("GL_OES_compressed_ETC2_RGB8_texture")) {
		compressed |= static_cast<uint32_t>(Kld::CompressedETC);
	}
	if (hasGlExtension("GL_KHR_texture_compression_astc_ldr")) {
		compressed |= static_cast<uint32_t>(Kld::CompressedASTC);
	}
	if (hasGlExtension("GL_IMG_texture_compression_pvrtc")) {
		compressed |= static_cast<uint32_t>(Kld::CompressedPVRTC);
	}
	capabilities.compressedFormats = compressed;
#endif

	capabilities.supportsCompute = computeSupported;
	capabilities.supportsStorageResources = computeSupported;
	capabilities.supportsTextureCompression = supportsBlockCompression();
	if (computeSupported) {
		capabilities.maxStorageBufferBindings =
			static_cast<std::uint32_t>(queryInteger(GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS));
		capabilities.maxStorageImageBindings = static_cast<std::uint32_t>(queryInteger(GL_MAX_IMAGE_UNITS));
	}
	// Explicit swapchain objects are a validated view of the context drawable.
	capabilities.supportsExplicitSwapchains = true;
	// OpenGL clip space has y growing upwards: NDC +1 is the top of the
	// framebuffer (HAL 1.2).
	capabilities.clipSpaceYAxis = Kld::ClipSpaceYAxis::Up;
	// Tessellation is core 4.0 on desktop GL and core 3.2 on OpenGL ES (EXT_tessellation_shader
	// there); the same version gate that decides compute is not the right one, so it is asked
	// separately.
#if KALDIGL_IS_GLES
	capabilities.supportsTessellation = glVersionAtLeast(version, 3, 2);
#else
	capabilities.supportsTessellation = glVersionAtLeast(version, 4, 0);
#endif
	// Ten-bit output (HAL 1.4): not offered here. The default framebuffer's format is the window
	// visual's, which the windowing layer - not this backend - chooses, so `presentationFormat`
	// stays `INVALID` (8-bit) and `supportsTenBitStorageImage` stays false. The format itself
	// translates (`GlUtil`: GL_RGB10_A2 with GL_UNSIGNED_INT_2_10_10_10_REV), so a caller can use
	// an `RGB10A2U` render target; it just cannot present it as ten bits through this path.
	// OpenGL timer queries (GL_TIMESTAMP) already report results in nanoseconds.
	capabilities.timestampPeriodNs = capabilities.supportsQueries ? 1.0f : 0.0f;
	capabilities.supportedPresentModes = Kld::PresentModeFlagFifo | Kld::PresentModeFlagImmediate;
	capabilities.maxInputAttachments = capabilities.maxColorAttachments;
	capabilities.supportsInputAttachments = capabilities.maxColorAttachments > 0;
	capabilities.supportsAsyncTransferQueue = false;
	capabilities.version = Kld::KaldiHalVersion1_6;

	return capabilities;
}

}
