#ifndef KALDIVKPIPELINECACHE_HPP
#define KALDIVKPIPELINECACHE_HPP
/**
 * @file VkPipelineCache.hpp
 * @brief On-disk store for Vulkan `VkPipelineCache` blobs (`KaldiVK`).
 *
 * Mirrors `GlProgramCache` on the OpenGL backends: the host attaches its own
 * `Elv::Io::System`, cache root, and optional diagnostic sink through
 * `kld_attach_shader_cache` (@ref MhShaderCacheBinding), and `KaldiVK` stores
 * its `VkPipelineCache` blob under `<directory>/vk/<key>.bin`.
 *
 * @section kaldivk_pipeline_cache_keys Key layout
 *
 * A `VkPipelineCache` blob is driver- and device-specific. The 128-bit FNV-1a
 * key therefore mixes `"kaldivk-pipeline-cache/1"`, `vendorID`, `deviceID`,
 * `driverVersion`, and the 16-byte `pipelineCacheUUID`. Every file carries a
 * 20-byte header (`'K','V','K','P'`, version `1`, `vendorID`, `deviceID`,
 * `byteSize`) validated before bytes are handed to `vkCreatePipelineCache`.
 */
#include "KldImplLib.h"
#include "VkPlatform.hpp"
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Elvavena/Util/Serialization/ElvChecksum.hpp>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Vk {

/** @brief Identity of one device/driver `VkPipelineCache` entry. */
struct MH_KALDI_IMPL_API VkPipelineCacheKey {
	/** @brief 128-bit FNV-1a hash used to name the cache file. */
	Elv::Util::Hash128 value {};

	/**
	 * @brief Reports whether the key is empty (default-constructed).
	 * @return True when both halves of @ref value are zero.
	 */
	[[nodiscard]] bool empty() const noexcept { return value.isZero(); }

	/**
	 * @brief Formats the key as a lower-case UUID (`8-4-4-4-12`).
	 * @return 36-character hexadecimal identifier string.
	 */
	[[nodiscard]] std::string toString() const;
};

/**
 * @brief Process-wide on-disk store for `KaldiVK`'s `VkPipelineCache` data.
 *
 * Safe to call without a live Vulkan device (for example from unit tests using
 * synthetic `VkPhysicalDeviceProperties` and `Euph::Io::Filesystem`).
 */
class MH_KALDI_IMPL_API PipelineCacheStore {
public:
	/** @brief Magic bytes (`KVKP`) prefixed to every stored entry. */
	static constexpr std::uint8_t kEntryMagic[4] = { 'K', 'V', 'K', 'P' };
	/** @brief Entry envelope format version. */
	static constexpr std::uint32_t kEntryVersion = 1u;
	/** @brief Byte size of the envelope header preceding the cache blob. */
	static constexpr std::size_t kHeaderSize = 20;

	/**
	 * @brief Installs the host's cache backing store, replacing any prior binding.
	 * @param iosys Host I/O system, or null to detach.
	 * @param directory Cache root; `KaldiVK` appends `vk/`.
	 * @param log Optional diagnostic sink receiving NUL-terminated messages.
	 * @param logUserData Opaque pointer forwarded to @p log.
	 */
	static void attach(Elv::Io::System* iosys, std::string_view directory,
					   void (*log)(void* userData, const char* message) = nullptr,
					   void* logUserData = nullptr);

	/** @brief Detaches the backing store; later loads and stores become no-ops. */
	static void detach() noexcept;

	/**
	 * @brief Reports whether a backing store is currently attached.
	 * @return True when both an `Elv::Io::System` and non-empty directory are set.
	 */
	[[nodiscard]] static bool attached() noexcept;

	/**
	 * @brief Forwards a diagnostic message to the host sink when present.
	 * @param message NUL-terminated text; not retained.
	 */
	static void report(const char* message) noexcept;

	/**
	 * @brief Computes the cache key for @p properties.
	 * @param properties Physical device properties identifying GPU and driver.
	 * @return Deterministic 128-bit cache key.
	 */
	[[nodiscard]] static VkPipelineCacheKey keyFor(const VkPhysicalDeviceProperties& properties) noexcept;

	/**
	 * @brief Returns the virtual path `<directory>/vk/<key>.bin`.
	 * @param key Cache key computed by keyFor().
	 * @return Entry path, or empty string when detached or @p key is empty.
	 */
	[[nodiscard]] static std::string pathFor(const VkPipelineCacheKey& key);

	/**
	 * @brief Loads and validates a stored `VkPipelineCache` blob for @p properties.
	 *
	 * Rejects missing, truncated, corrupt, or mismatched-vendor/device entries
	 * without throwing.
	 *
	 * @param properties Physical device properties to match.
	 * @param bytes Output vector populated with the raw Vulkan cache blob on hit.
	 * @return True on a validated cache hit, false otherwise.
	 */
	[[nodiscard]] static bool load(const VkPhysicalDeviceProperties& properties,
								   std::vector<std::uint8_t>& bytes);

	/**
	 * @brief Stores a `VkPipelineCache` blob for @p properties.
	 * @param properties Physical device properties identifying the blob.
	 * @param bytes Raw bytes returned by `vkGetPipelineCacheData`.
	 * @return True when the entry was written successfully.
	 */
	static bool store(const VkPhysicalDeviceProperties& properties,
					  std::span<const std::uint8_t> bytes);

	/** @brief Validated cache hits recorded since startup or resetCounters(). */
	[[nodiscard]] static std::uint64_t hits() noexcept;
	/** @brief Cache misses (missing, corrupt, or mismatched) recorded. */
	[[nodiscard]] static std::uint64_t misses() noexcept;
	/** @brief Successful cache writes recorded. */
	[[nodiscard]] static std::uint64_t stores() noexcept;
	/** @brief Resets hit/miss/store counters to zero. */
	static void resetCounters() noexcept;
};

} // namespace Vk

#endif // KALDIVKPIPELINECACHE_HPP
