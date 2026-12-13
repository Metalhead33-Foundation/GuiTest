#ifndef KALDIGLPROGRAMCACHE_HPP
#define KALDIGLPROGRAMCACHE_HPP
/**
 * @file GlProgramCache.hpp
 * @brief On-disk store for the driver's linked-program binaries (KaldiGL / KaldiGLES).
 *
 * The SPIR-V cache in Lotte removes shader *compilation* from a warm start, and
 * SPIRV-Cross removes the translation's cost, but the driver still compiles the
 * GLSL it is handed. `glGetProgramBinary` (core GL 4.1) and
 * `glGetProgramBinaryOES` return that compiled program as an opaque blob that
 * `glProgramBinary` / `glProgramBinaryOES` install again without recompiling, which
 * is the only artefact that can remove the last step.
 *
 * @section kaldigl_program_cache_ownership Who owns what
 *
 * The backend owns nothing: the host attaches its own `Elv::Io::System`, the cache
 * root and an optional log sink through `kld_attach_shader_cache`
 * (@ref MhShaderCacheBinding), and this class only turns that into files.
 *
 * @section kaldigl_program_cache_keys What the key is made of
 *
 * A program binary is **not portable**: it is the driver's own IR for one program on
 * one GPU with one driver build. The key therefore mixes the driver identity
 * (`GL_VENDOR`, `GL_RENDERER`, `GL_VERSION`) into a 128-bit hash over the module
 * words of every stage, and an entry copied to another machine simply misses.
 *
 * @note The key cannot merge with Lotte's shader id: that one is derived from the
 * WGSL source and never reaches a backend, which only ever sees
 * `Kld::ShaderBinaryDescriptor`. Both are content-addressed, in two namespaces:
 * `shadercache/vulkan/<id>.spv` (one per stage) and `shadercache/gl/<key>.bin` (one
 * per linked program).
 */
#include "GlBackend.hpp"
#include <Kaldi/KaldiOperation.hpp>
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Elvavena/Util/Serialization/ElvChecksum.hpp>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace KALDIGL_NS {

/** @brief Identity of one linked program in the on-disk cache. */
struct GlProgramKey {
	/** @brief The 128-bit hash a file name is derived from. */
	Elv::Util::Hash128 value {};

	/**
	 * @brief Reports whether the key was never computed.
	 * @return True for the default-constructed value.
	 */
	[[nodiscard]] bool empty() const noexcept { return value.isZero(); }

	/**
	 * @brief Formats the key as a UUID.
	 * @return 36 characters, lower-case hexadecimal, `8-4-4-4-12`.
	 */
	[[nodiscard]] std::string toString() const;
};

/**
 * @brief The process-wide program-binary cache of one backend library.
 *
 * There is exactly one instance per loaded backend (`KaldiGL` and `KaldiGLES` are
 * separate libraries, so they get separate instances), which matches the HAL's
 * current one-device-per-process reality and keeps the C ABI free of a cache handle.
 *
 * @note Every entry point requires a current context; `keyFor()` reads the driver
 * strings and may only be called after one is made current.
 */
class ProgramCache {
public:
	/**
	 * @brief Installs the host's store, replacing any previous binding.
	 * @param iosys The host's I/O system, or null to detach.
	 * @param directory Cache root; the backend appends its dialect subdirectory.
	 * @param log Optional diagnostic sink, called with NUL-terminated text.
	 * @param logUserData Forwarded to @p log unchanged.
	 */
	static void attach(Elv::Io::System* iosys, std::string_view directory,
					   void (*log)(void* userData, const char* message) = nullptr,
					   void* logUserData = nullptr);

	/** @brief Detaches the store; later lookups and stores become no-ops. */
	static void detach() noexcept;

	/**
	 * @brief Reports whether a store is installed.
	 * @return True when lookups and stores are attempted at all.
	 */
	static bool attached() noexcept;

	/**
	 * @brief Forwards one diagnostic line to the host's sink, if it has one.
	 * @param message NUL-terminated text; not stored.
	 */
	static void report(const char* message) noexcept;

	/**
	 * @brief Computes the key of a stage set.
	 * @param binaries Stages handed to the pipeline creation command.
	 * @param count Number of entries in @p binaries.
	 * @return The key, or an empty one when no cache is attached.
	 */
	static GlProgramKey keyFor(const Kld::ShaderBinaryDescriptor* binaries, std::uint32_t count) noexcept;

	/**
	 * @brief Path of one entry, whether or not it exists.
	 * @param key Program identity.
	 * @return For example `/shadercache/gl/<key>.bin`; empty when detached.
	 */
	static std::string pathFor(const GlProgramKey& key);

	/**
	 * @brief Reads a program binary.
	 *
	 * A missing entry, a corrupt entry and a detached cache are all reported as
	 * `false`; nothing is thrown, because a cache must never fail a pipeline.
	 *
	 * @param key Program identity.
	 * @param binaryFormat Receives the driver's `GLenum` format token.
	 * @param bytes Receives the driver blob.
	 * @return True when a usable entry was read.
	 */
	static bool load(const GlProgramKey& key, std::uint32_t& binaryFormat,
					 std::vector<std::uint8_t>& bytes);

	/**
	 * @brief Writes a program binary, creating its directory.
	 * @param key Program identity.
	 * @param binaryFormat The driver's `GLenum` format token.
	 * @param bytes The driver blob.
	 * @return True when the entry was written.
	 */
	static bool store(const GlProgramKey& key, std::uint32_t binaryFormat,
					  std::span<const std::uint8_t> bytes);

	/** @brief Lookups served from storage since the process started. */
	static std::uint64_t hits() noexcept;
	/** @brief Lookups that had to compile and link. */
	static std::uint64_t misses() noexcept;
	/** @brief Entries written since the process started. */
	static std::uint64_t stores() noexcept;
};

} // namespace KALDIGL_NS
#endif // KALDIGLPROGRAMCACHE_HPP
