#ifndef LTESHADERCACHE_HPP
#define LTESHADERCACHE_HPP
/**
 * @file LteShaderCache.hpp
 * @brief Content-addressed on-disk cache for compiled shader artefacts.
 *
 * @section lteshadercache_why Why a cache
 *
 * Compiling WGSL is the slowest thing between `main()` and the first frame:
 * Naga parses, validates and writes SPIR-V for every stage of every pipeline,
 * and the GUI and text pipelines alone are four stages. The output never changes
 * for the same compiler, the same source and the same options, so paying for it
 * on every launch pays for nothing.
 *
 * The cache makes that work happen once. It is deliberately *not* an asset
 * pipeline: nothing here decides what to compile, and nothing is ever served from
 * the cache to a caller whose source would not have produced the same key. It is
 * the smallest thing that turns "compile at start-up" into "compile once".
 *
 * @section lteshadercache_id The identity of a shader
 *
 * An entry is named by a 128-bit hash of everything that can change the bytes:
 * the fully include-expanded source, the entry point, the stage, the source
 * language, the debug-info flag, and the identity of the compiler itself
 * (`Lotte::Gfx::shaderToolchainTag`). Nothing else takes part - not a file name,
 * not a timestamp, not the window size - so renaming a shader or moving a mount
 * point keeps its entry, while upgrading Naga invalidates every entry.
 *
 * @note The hash covers the source *after* Lotte expanded its `#include` lines,
 * because that is the text Naga reads. Hashing the authored file and its includes
 * separately would add a second, redundant way to invalidate the same entry.
 *
 * The identifier is cross-API on purpose: the same shader, compiled for two
 * backends, has one identity and therefore one name in two directories.
 *
 * @section lteshadercache_layout On-disk layout
 *
 * @code
 * <directory>/
 *   vulkan/<id>.spv      the SPIR-V module itself, byte for byte
 *   gl/<id>.glsl         reserved: SPIRV-Cross output for desktop GL
 *   gles/<id>.glsl       reserved: SPIRV-Cross output for OpenGL ES
 *   d3d11/<id>.hlsl      reserved: SPIRV-Cross output
 *   d3d11/<id>.dxil      reserved: FXC/DXC output
 *   d3d12/<id>.hlsl      reserved: SPIRV-Cross output
 *   d3d12/<id>.dxil      reserved: FXC/DXC output
 * @endcode
 *
 * Only the `vulkan` row is produced by Lotte itself; the others are the contract
 * the GL and D3D backends use when they cross-compile, which is why the
 * vocabulary is defined here rather than in each backend. See
 * `docs/graphics/SHADER_CACHE.md`.
 *
 * @section lteshadercache_integrity Integrity and failure
 *
 * An entry holds the artefact and nothing else: `<id>.spv` *is* a SPIR-V module,
 * so `spirv-dis` and `spirv-val` read it directly and a build tool can copy it
 * without understanding this class. The price of that choice is that the file has
 * no checksum of its own, so the guarantees are:
 *
 * - a write is a single whole-file write, and the entry is written only after the
 *   compiler produced it, so a torn entry needs a crash during that write;
 * - a load validates what it can cheaply (non-empty, word-aligned, SPIR-V magic)
 *   and reports anything else as rejected rather than handing it to a driver;
 * - a rejected entry stays on disk and is overwritten by the next store, because
 *   the I/O seam has no rename and a remove would fail on a read-only mount.
 *
 * A cache miss is never an error. The caller compiles, the cache stores, and a
 * store that fails is counted and ignored: shader compilation must not depend on
 * a writable disk.
 */
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Elvavena/Util/ElvChecksum.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Lotte/LotteLib.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Gfx {

/**
 * @brief Graphics API an artefact was produced for.
 *
 * The enumerator names a subdirectory of the cache, which is what lets one shader
 * identity hold several formats at once.
 */
enum class ShaderCacheTarget : std::uint8_t {
	/** @brief Vulkan: the SPIR-V @ref compileShaderProgram emits. */
	Vulkan,
	/** @brief Desktop OpenGL: SPIR-V, or GLSL from SPIRV-Cross. */
	Gl,
	/** @brief OpenGL ES: GLSL from SPIRV-Cross. */
	Gles,
	/** @brief Direct3D 11: HLSL from SPIRV-Cross, or DXIL from FXC/DXC. */
	D3D11,
	/** @brief Direct3D 12: HLSL from SPIRV-Cross, or DXIL from DXC. */
	D3D12
};

/**
 * @brief Lower-case directory name of a cache target.
 * @param target Target to name.
 * @return The subdirectory name, for example `"vulkan"`.
 */
MH_LOTTE_API const char* shaderCacheTargetName(ShaderCacheTarget target) noexcept;

/**
 * @brief Kind of artefact an entry stores; decides the file extension.
 *
 * The list is the vocabulary the backends share with Lotte, so that a GL or D3D
 * backend can look up (and later store) its own artefact beside the SPIR-V rather
 * than inventing a second cache.
 */
enum class ShaderArtifactKind : std::uint8_t {
	/** @brief A SPIR-V module (`.spv`). */
	SpirV,
	/** @brief Desktop GLSL source (`.glsl`). */
	Glsl,
	/** @brief GLSL ES source (`.glsl`). */
	GlslEs,
	/** @brief HLSL source (`.hlsl`). */
	Hlsl,
	/** @brief DXIL container (`.dxil`). */
	Dxil,
	/** @brief A driver-specific linked program blob (`.bin`). */
	ProgramBinary
};

/**
 * @brief Lower-case name of an artefact kind, for logs and diagnostics.
 * @param kind Kind to name.
 * @return The name, for example `"spirv"`.
 */
MH_LOTTE_API const char* shaderArtifactKindName(ShaderArtifactKind kind) noexcept;

/**
 * @brief File extension of an artefact kind, without the dot.
 * @param kind Kind to name.
 * @return The extension, for example `"spv"`.
 */
MH_LOTTE_API const char* shaderArtifactKindExtension(ShaderArtifactKind kind) noexcept;

/**
 * @brief Reports whether an artefact is text rather than a binary blob.
 * @param kind Kind to classify.
 * @return True for GLSL and HLSL, false for SPIR-V, DXIL and program binaries.
 */
MH_LOTTE_API bool shaderArtifactIsText(ShaderArtifactKind kind) noexcept;

/**
 * @brief The 16-byte identity of one compiled shader.
 *
 * The value is a @ref Elv::Util::Hash128 and its text form is a UUID:
 * 36 characters, lower-case hexadecimal, `8-4-4-4-12`. That form is what an
 * entry is called, so an id survives copying the cache between machines as long
 * as the compiler and the source are the same.
 */
struct MH_LOTTE_API ShaderId {
	/** @brief The hash itself. */
	Elv::Util::Hash128 value {};

	/**
	 * @brief Reports whether the id was never computed.
	 * @return True for the default-constructed value.
	 */
	[[nodiscard]] bool empty() const noexcept { return value.isZero(); }

	/**
	 * @brief Formats the id as a UUID.
	 * @return 36 characters, lower-case hexadecimal with four dashes: the entry's
	 *         base name.
	 */
	[[nodiscard]] std::string toString() const;

	/**
	 * @brief Parses an id from its UUID form or from 32 bare hex digits.
	 * @param text Text to parse; either case is accepted, dashes are ignored.
	 * @return The id, or nothing when the text is not a 128-bit hash.
	 */
	[[nodiscard]] static std::optional<ShaderId> fromString(std::string_view text);

	/**
	 * @brief Compares two ids for equality.
	 * @param other Id to compare against.
	 * @return True when both halves of the hash are equal.
	 */
	[[nodiscard]] bool operator==(const ShaderId& other) const noexcept = default;

	/**
	 * @brief Compares two ids.
	 * @param other Id to compare against.
	 * @return The three-way comparison of the underlying hashes.
	 */
	[[nodiscard]] std::strong_ordering operator<=>(const ShaderId& other) const noexcept = default;
};

/**
 * @brief Everything about one stage that can change its compiled bytes.
 *
 * A caller fills this in from the same data it would hand to
 * @ref compileShaderProgram, which is what keeps the key and the compile path
 * from drifting apart.
 */
struct ShaderCacheKey {
	/** @brief Language the source is written in. */
	ShaderSourceLanguage language = ShaderSourceLanguage::Wgsl;
	/** @brief Stage the source implements. */
	Kld::ShaderStage stage = Kld::ShaderStage::Vertex;
	/** @brief Entry point name the artefact was built for. */
	std::string_view entryPoint = "main";
	/** @brief Fully include-expanded source text. */
	std::string_view source;
	/**
	 * @brief Whether debug information was requested.
	 *
	 * The flag is part of the key because it changes the emitted module
	 * (`OpSource`/`OpLine`).
	 */
	bool generateDebugInfo = false;
	/**
	 * @brief Debug name of the stage.
	 *
	 * Only hashed when @ref generateDebugInfo is set, because only then does the
	 * name reach the module. Renaming a shader therefore keeps its entry in the
	 * default configuration.
	 */
	std::string_view debugName;
};

/**
 * @brief Computes the identity of one stage.
 *
 * The hash is over length-prefixed fields, so two different keys cannot produce
 * the same byte stream by concatenation (`"ab"` + `"c"` and `"a"` + `"bc"`).
 *
 * @param key Stage description; @ref ShaderCacheKey::source must already be
 *        include-expanded.
 * @param toolchainTag Identity of the compiler; see @ref shaderToolchainTag.
 * @return The 128-bit shader id.
 */
MH_LOTTE_API ShaderId computeShaderId(const ShaderCacheKey& key, std::string_view toolchainTag);

/**
 * @brief Construction-time settings of @ref ShaderCache.
 */
struct ShaderCacheSettings {
	/**
	 * @brief I/O system the entries live in.
	 *
	 * A PhysFS system writes into its write directory; a plain filesystem system
	 * writes where it is pointed. Null disables the cache entirely.
	 */
	Elv::Io::System* iosys = nullptr;
	/**
	 * @brief Root directory of the cache.
	 *
	 * A trailing separator is stripped, so `/shadercache` and `/shadercache/`
	 * produce the same paths. An empty or separator-only value means the root of
	 * the mounted tree.
	 */
	std::string directory = "/shadercache";
	/** @brief Set to false to compile every time while still keeping the stats. */
	bool readEnabled = true;
	/**
	 * @brief Set to false to stop writing new entries.
	 *
	 * Useful on a read-only mount: a miss still compiles, it just is not stored.
	 */
	bool writeEnabled = true;
};

/**
 * @brief Counters a @ref ShaderCache keeps for the lifetime of the process.
 *
 * @note @ref compileNanos is filled by @ref compileShaderProgram, not by the
 * cache: it is the time spent in the shader compiler for the stages this cache
 * was handed, which is the number that answers "how much of the start-up is
 * Naga".
 */
struct ShaderCacheStats {
	std::uint64_t hits = 0;          ///< Entries served from storage.
	std::uint64_t misses = 0;        ///< Lookups that found nothing.
	std::uint64_t rejected = 0;      ///< Entries found but refused as invalid.
	std::uint64_t stores = 0;        ///< Entries written successfully.
	std::uint64_t storeFailures = 0; ///< Writes that could not be completed.
	std::uint64_t bytesRead = 0;     ///< Payload bytes served.
	std::uint64_t bytesWritten = 0;  ///< Payload bytes stored.
	std::uint64_t compileNanos = 0;  ///< Time spent in the shader compiler.
	std::uint64_t ioNanos = 0;       ///< Time spent inside load() and store().

	/**
	 * @brief Lookups in total, whether they hit or not.
	 * @return The sum of @ref hits, @ref misses and @ref rejected.
	 */
	[[nodiscard]] std::uint64_t lookups() const noexcept
	{
		return hits + misses + rejected;
	}
};

/**
 * @brief Checks that a stored payload is usable for its kind.
 *
 * A SPIR-V payload must be non-empty, word-aligned and begin with the SPIR-V
 * magic number; text payloads and DXIL containers must be non-empty. This is the
 * cheap half of integrity (see @ref lteshadercache_integrity): it keeps a
 * truncated or foreign file from reaching a driver, and it cannot detect an
 * in-place bit flip inside an otherwise well-formed module.
 *
 * @param kind Kind the payload claims to be.
 * @param payload Bytes read from the cache.
 * @return True when the payload may be handed to the backend.
 */
MH_LOTTE_API bool shaderArtifactIsValid(ShaderArtifactKind kind, std::span<const std::byte> payload) noexcept;

/**
 * @brief Content-addressed store for compiled shader artefacts.
 *
 * The class is a thin, stateless-with-respect-to-shaders wrapper over an
 * `Elv::Io::System`: it computes no identity (that is @ref computeShaderId), it
 * does not compile, and it never decides that a cached entry is stale - the key
 * either matches or it does not. That is why it can be shared by the runtime
 * compiler, a build-time tool and a future backend cross-compiler without any of
 * them agreeing on a policy.
 *
 * @note Like @ref compileShaderProgram, an instance is used from one thread at a
 * time; the counters are plain integers and are not synchronized.
 *
 * @code
 * Lotte::Gfx::ShaderCacheSettings settings;
 * settings.iosys = &iosys;                    // any Elv::Io::System
 * settings.directory = "/shadercache";
 * Lotte::Gfx::ShaderCache cache(settings);
 * // compileShaderProgram(..., &cache) consults it for every stage
 * @endcode
 */
class MH_LOTTE_API ShaderCache {
public:
	/**
	 * @brief Creates a cache over the configured I/O system.
	 * @param settings Storage and policy knobs; a null I/O system disables the cache.
	 */
	explicit ShaderCache(ShaderCacheSettings settings);

	/** @brief The settings this cache was created with. */
	const ShaderCacheSettings& settings() const noexcept { return settings_; }

	/**
	 * @brief Reports whether the cache can be used at all.
	 * @return True when an I/O system and a directory are configured.
	 */
	bool enabled() const noexcept;

	/**
	 * @brief Reports whether lookups are attempted.
	 * @return True when @ref enabled and @ref ShaderCacheSettings::readEnabled.
	 */
	bool readEnabled() const noexcept;

	/**
	 * @brief Reports whether new entries are written.
	 * @return True when @ref enabled and @ref ShaderCacheSettings::writeEnabled.
	 */
	bool writeEnabled() const noexcept;

	/**
	 * @brief Absolute-in-the-virtual-tree path of one target's directory.
	 * @param target Target whose directory is wanted.
	 * @return For example `/shadercache/vulkan`.
	 */
	std::string directoryFor(ShaderCacheTarget target) const;

	/**
	 * @brief Path of one artefact, whether or not it exists.
	 * @param id Shader identity (@ref computeShaderId).
	 * @param target Target the artefact was produced for.
	 * @param kind Kind of artefact.
	 * @return For example `/shadercache/vulkan/<id>.spv`.
	 */
	std::string pathFor(const ShaderId& id, ShaderCacheTarget target, ShaderArtifactKind kind) const;

	/**
	 * @brief Reads an artefact if a valid entry exists.
	 *
	 * A miss and a rejected entry are both reported as `false`; @ref stats tells
	 * them apart. Nothing is thrown: an I/O failure is a miss.
	 *
	 * @param id Shader identity to look up.
	 * @param target Target the artefact must have been produced for.
	 * @param kind Kind of artefact to read.
	 * @param payload Receives the bytes on a hit; cleared on a miss.
	 * @return True when a usable entry was read.
	 */
	bool load(const ShaderId& id, ShaderCacheTarget target, ShaderArtifactKind kind,
			  std::vector<std::byte>& payload);

	/**
	 * @brief Writes an artefact, creating its directory.
	 *
	 * The payload is written in one call; a failure is counted in
	 * @ref ShaderCacheStats::storeFailures and reported as `false`, because a
	 * cache that cannot write must not fail the compile that produced the data.
	 *
	 * @param id Shader identity the payload belongs to.
	 * @param target Target the artefact was produced for.
	 * @param kind Kind of artefact.
	 * @param payload Bytes to store.
	 * @return True when the entry was written.
	 */
	bool store(const ShaderId& id, ShaderCacheTarget target, ShaderArtifactKind kind,
			   std::span<const std::byte> payload);

	/**
	 * @brief Deletes one entry, if it exists.
	 * @param id Shader identity to drop.
	 * @param target Target whose entry is dropped.
	 * @param kind Kind of artefact to drop.
	 * @return True when a file was removed.
	 */
	bool remove(const ShaderId& id, ShaderCacheTarget target, ShaderArtifactKind kind);

	/** @brief The counters collected so far. */
	const ShaderCacheStats& stats() const noexcept { return stats_; }

	/** @brief Zeroes every counter. */
	void resetStats() noexcept { stats_ = {}; }

	/**
	 * @brief Adds one compiler run to @ref ShaderCacheStats::compileNanos.
	 * @param elapsed Wall-clock time the compiler was inside the bridge.
	 */
	void addCompileTime(std::chrono::nanoseconds elapsed) noexcept;

private:
	/**
	 * @brief Creates a directory and its missing parents.
	 * @param path Virtual path to create.
	 * @return True when the directory exists afterwards.
	 */
	bool ensureDirectory(std::string_view path);

	/** @brief Storage and policy knobs. */
	ShaderCacheSettings settings_;
	/** @brief Counters for this instance. */
	ShaderCacheStats stats_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTESHADERCACHE_HPP
