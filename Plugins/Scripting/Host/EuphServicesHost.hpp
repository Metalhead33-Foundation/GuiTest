#ifndef MH_SCRIPTING_HOST_EUPHSERVICESHOST_HPP
#define MH_SCRIPTING_HOST_EUPHSERVICESHOST_HPP
/**
 * @file EuphServicesHost.hpp
 * @brief Thin header-only host facade exposing high-level `Euphemy` services to scripts and Wasm.
 *
 * Covers localization (`Euph::Loc::Localization`), scoped INI config (`Euph::Conf::Configuration`),
 * atomic save slots (`Euph::Io::SaveStorage`), and deterministic simplex/fBM noise
 * (`Euph::Util::Noise`). Filesystem, clocks, random, and whitelisted networking belong to WASI
 * (`docs/WASI.md`); OS watchers, TLS, memory-mapped files, and codecs stay strictly native.
 */
#include <Euphemy/Config/EuphConfiguration.hpp>
#include <Euphemy/Io/EuphSaveStorage.hpp>
#include <Euphemy/Localization/EuphLocalization.hpp>
#include <Euphemy/Util/EuphNoise.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <vector>

namespace Mh::Scripting::Host::EuphServices {

/** @brief Non-owning host pointers backing the `EuphServices` script module. */
struct Context {
	/** @brief Optional localization table for caption lookups. */
	Euph::Loc::Localization* localization = nullptr;
	/** @brief Optional typed configuration store (keys use type prefixes: `s`/`i`/`f`/`b`). */
	Euph::Conf::Configuration* config = nullptr;
	/** @brief Optional atomic CRC-32C save storage root. */
	Euph::Io::SaveStorage* saves = nullptr;
	/** @brief Active BCP-47/language label reported to scripts. */
	std::string language = "en";
};

/** @brief Returns a mutable reference to the active `EuphServices` host context pointer. */
inline Context*& activeHost() noexcept
{
	static Context* host = nullptr;
	return host;
}

/** @brief Installs the active `EuphServices` host context (must outlive script calls). */
inline void setHost(Context& host) noexcept
{
	activeHost() = &host;
}

/** @brief Clears the active `EuphServices` host context pointer. */
inline void clearHost() noexcept
{
	activeHost() = nullptr;
}

/** @brief Translates @p key using the active `Localization` table, falling back to @p key. */
inline std::string locTranslate(std::string key)
{
	const Context* c = activeHost();
	if (c == nullptr || c->localization == nullptr) return key;
	return std::string(c->localization->text(key));
}

/** @brief Returns true when @p key exists in the active `Localization` table. */
inline bool locHasKey(std::string key)
{
	const Context* c = activeHost();
	return c != nullptr && c->localization != nullptr && c->localization->contains(key);
}

/** @brief Returns the configured language identifier (e.g. `"en"`). */
inline std::string locLanguage()
{
	const Context* c = activeHost();
	return c != nullptr ? c->language : std::string();
}

/** @brief Reads a string key (`s...`) from `Configuration`, returning @p fallback when missing. */
inline std::string cfgGetString(std::string section, std::string key, std::string fallback)
{
	Context* c = activeHost();
	if (c == nullptr || c->config == nullptr) return fallback;
	auto& sec = c->config->getSections()[section];
	return std::string(sec.getString(key, fallback));
}

/** @brief Writes a string key (`s...`) into `Configuration`. */
inline bool cfgSetString(std::string section, std::string key, std::string value)
{
	Context* c = activeHost();
	if (c == nullptr || c->config == nullptr || key.empty()) return false;
	c->config->getSections()[section].setString(key, value);
	return true;
}

/** @brief Reads an integer key (`i...`) from `Configuration`. */
inline std::int32_t cfgGetInt(std::string section, std::string key, std::int32_t fallback)
{
	Context* c = activeHost();
	if (c == nullptr || c->config == nullptr) return fallback;
	return static_cast<std::int32_t>(c->config->getSections()[section].getInteger(key, fallback));
}

/** @brief Writes an integer key (`i...`) into `Configuration`. */
inline bool cfgSetInt(std::string section, std::string key, std::int32_t value)
{
	Context* c = activeHost();
	if (c == nullptr || c->config == nullptr || key.empty()) return false;
	c->config->getSections()[section].setInt(key, value);
	return true;
}

/** @brief Reads a floating-point key (`f...`) from `Configuration`. */
inline float cfgGetFloat(std::string section, std::string key, float fallback)
{
	Context* c = activeHost();
	if (c == nullptr || c->config == nullptr) return fallback;
	return static_cast<float>(c->config->getSections()[section].getFloat(key, fallback));
}

/** @brief Writes a floating-point key (`f...`) into `Configuration`. */
inline bool cfgSetFloat(std::string section, std::string key, float value)
{
	Context* c = activeHost();
	if (c == nullptr || c->config == nullptr || key.empty()) return false;
	c->config->getSections()[section].setFloat(key, value);
	return true;
}

/** @brief Reads a boolean key (`b...`) from `Configuration`. */
inline bool cfgGetBool(std::string section, std::string key, bool fallback)
{
	Context* c = activeHost();
	if (c == nullptr || c->config == nullptr) return fallback;
	return c->config->getSections()[section].getBool(key, fallback);
}

/** @brief Writes a boolean key (`b...`) into `Configuration`. */
inline bool cfgSetBool(std::string section, std::string key, bool value)
{
	Context* c = activeHost();
	if (c == nullptr || c->config == nullptr || key.empty()) return false;
	c->config->getSections()[section].setBool(key, value);
	return true;
}

/** @brief Returns true when @p section contains @p key. */
inline bool cfgHasKey(std::string section, std::string key)
{
	Context* c = activeHost();
	if (c == nullptr || c->config == nullptr) return false;
	auto sit = c->config->find(section);
	if (sit == c->config->end()) return false;
	const auto& container = sit->second.getContainer();
	return container.find(key) != container.end();
}

/** @brief Atomically writes UTF-8 text into CRC-32C save slot @p slotName. */
inline bool saveWriteText(std::string slotName, std::string text)
{
	const Context* c = activeHost();
	if (c == nullptr || c->saves == nullptr) return false;
	const std::span<const std::byte> bytes(
		reinterpret_cast<const std::byte*>(text.data()), text.size());
	return c->saves->writeRaw(slotName, bytes) == Euph::Io::SaveStorageStatus::Ok;
}

/** @brief Reads verified UTF-8 text from save slot @p slotName (empty if missing/corrupt). */
inline std::string saveReadText(std::string slotName)
{
	const Context* c = activeHost();
	if (c == nullptr || c->saves == nullptr) return {};
	std::vector<std::byte> bytes;
	if (c->saves->readRaw(slotName, bytes) != Euph::Io::SaveStorageStatus::Ok) {
		return {};
	}
	return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

/** @brief Returns true when save slot @p slotName exists. */
inline bool saveHasSlot(std::string slotName)
{
	const Context* c = activeHost();
	return c != nullptr && c->saves != nullptr && c->saves->exists(slotName);
}

/** @brief Removes save slot @p slotName; returns true when deleted. */
inline bool saveDeleteSlot(std::string slotName)
{
	const Context* c = activeHost();
	if (c == nullptr || c->saves == nullptr) return false;
	return c->saves->removeSlot(slotName) == Euph::Io::SaveStorageStatus::Ok;
}

/** @brief Evaluates deterministic 2D simplex noise in `[-1, 1]` for @p seed. */
inline float noiseSimplex2D(std::uint32_t seed, float x, float y)
{
	const auto perm = Euph::Util::Noise::makeSimplexPermutation(seed);
	return Euph::Util::Noise::simplexNoise2D(perm, x, y);
}

/** @brief Evaluates deterministic 2D fractal Brownian motion (fBM) over simplex noise. */
inline float noiseFbm2D(std::uint32_t seed, float x, float y, std::int32_t octaves)
{
	const std::int32_t count = octaves < 1 ? 1 : (octaves > 12 ? 12 : octaves);
	const auto perm = Euph::Util::Noise::makeSimplexPermutation(seed);
	float sum = 0.0f;
	float amp = 0.5f;
	float freq = 1.0f;
	float norm = 0.0f;
	for (std::int32_t i = 0; i < count; ++i) {
		sum += amp * Euph::Util::Noise::simplexNoise2D(perm, x * freq, y * freq);
		norm += amp;
		amp *= 0.5f;
		freq *= 2.0f;
	}
	return norm > 0.0f ? (sum / norm) : 0.0f;
}

} // namespace Mh::Scripting::Host::EuphServices

#endif // MH_SCRIPTING_HOST_EUPHSERVICESHOST_HPP
