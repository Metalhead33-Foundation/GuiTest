/**
 * @file LteShaderCache.cpp
 * @brief Implements the content-addressed shader cache declared in LteShaderCache.hpp.
 *
 * Nothing here compiles a shader: this file turns a key into an identity, a
 * directory layout and a set of I/O calls, and it is deliberately ignorant of
 * Naga, of Kaldi and of the backend that will consume the bytes. The one policy it
 * does own is validation on load, which is the only place a corrupt file could
 * otherwise reach a driver.
 */
#include "LteShaderCache.hpp"
#include <algorithm>
#include <cstring>
#include <exception>
#include <utility>

namespace Lotte {
namespace Gfx {

namespace {

/** @brief Magic number every SPIR-V module starts with, little-endian in the file. */
constexpr std::uint32_t spirvMagic = 0x07230203u;

/** @brief Identity of the key layout; changing it invalidates every entry. */
constexpr std::string_view cacheFormatTag = "lotte-shader-cache/1";

/** @brief Removes trailing separators so paths can be joined with one. */
std::string_view trimSeparators(std::string_view path) noexcept
{
	while (!path.empty() && (path.back() == '/' || path.back() == '\\')) {
		path.remove_suffix(1);
	}
	return path;
}

/** @brief Nanoseconds between @p started and now, for the stats counters. */
std::uint64_t elapsedNanos(std::chrono::steady_clock::time_point started) noexcept
{
	return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
		std::chrono::steady_clock::now() - started).count());
}

/** @brief Lower-case hexadecimal digit of a 0..15 value. */
char hexDigit(unsigned value) noexcept
{
	return value < 10 ? static_cast<char>('0' + value) : static_cast<char>('a' + (value - 10));
}

/** @brief Value of a hexadecimal digit, or 16 when the character is not one. */
unsigned hexValue(char character) noexcept
{
	if (character >= '0' && character <= '9') {
		return static_cast<unsigned>(character - '0');
	}
	if (character >= 'a' && character <= 'f') {
		return static_cast<unsigned>(character - 'a') + 10u;
	}
	if (character >= 'A' && character <= 'F') {
		return static_cast<unsigned>(character - 'A') + 10u;
	}
	return 16u;
}

/** @brief Appends one 64-bit word as 16 lower-case hexadecimal digits. */
void appendHex16(std::string& out, std::uint64_t value)
{
	char digits[16];
	for (int index = 15; index >= 0; --index) {
		digits[index] = hexDigit(static_cast<unsigned>(value & 0xFu));
		value >>= 4;
	}
	out.append(digits, sizeof(digits));
}

/**
 * @brief Folds one field into the key hash.
 *
 * Every field is length-prefixed, so concatenation cannot make two different keys
 * hash the same byte stream. The length is 32 bits because a shader source is far
 * below that and a wider prefix would not buy anything.
 */
void feedString(Elv::Util::Fnv1a128& hasher, std::string_view text)
{
	const std::uint32_t length = static_cast<std::uint32_t>(text.size());
	const std::byte header[4] {
		std::byte(length & 0xFFu),
		std::byte((length >> 8) & 0xFFu),
		std::byte((length >> 16) & 0xFFu),
		std::byte((length >> 24) & 0xFFu)
	};
	hasher.update(header);
	hasher.update(std::as_bytes(std::span<const char>(text.data(), text.size())));
}

} // namespace

const char* shaderCacheTargetName(ShaderCacheTarget target) noexcept
{
	switch (target) {
	case ShaderCacheTarget::Vulkan: return "vulkan";
	case ShaderCacheTarget::Gl: return "gl";
	case ShaderCacheTarget::Gles: return "gles";
	case ShaderCacheTarget::D3D11: return "d3d11";
	case ShaderCacheTarget::D3D12: return "d3d12";
	}
	return "vulkan";
}

const char* shaderArtifactKindName(ShaderArtifactKind kind) noexcept
{
	switch (kind) {
	case ShaderArtifactKind::SpirV: return "spirv";
	case ShaderArtifactKind::Glsl: return "glsl";
	case ShaderArtifactKind::GlslEs: return "glsl-es";
	case ShaderArtifactKind::Hlsl: return "hlsl";
	case ShaderArtifactKind::Dxil: return "dxil";
	case ShaderArtifactKind::ProgramBinary: return "program-binary";
	}
	return "spirv";
}

const char* shaderArtifactKindExtension(ShaderArtifactKind kind) noexcept
{
	switch (kind) {
	case ShaderArtifactKind::SpirV: return "spv";
	case ShaderArtifactKind::Glsl: return "glsl";
	case ShaderArtifactKind::GlslEs: return "glsl";
	case ShaderArtifactKind::Hlsl: return "hlsl";
	case ShaderArtifactKind::Dxil: return "dxil";
	case ShaderArtifactKind::ProgramBinary: return "bin";
	}
	return "spv";
}

bool shaderArtifactIsText(ShaderArtifactKind kind) noexcept
{
	switch (kind) {
	case ShaderArtifactKind::Glsl:
	case ShaderArtifactKind::GlslEs:
	case ShaderArtifactKind::Hlsl:
		return true;
	case ShaderArtifactKind::SpirV:
	case ShaderArtifactKind::Dxil:
	case ShaderArtifactKind::ProgramBinary:
		return false;
	}
	return false;
}

bool shaderArtifactIsValid(ShaderArtifactKind kind, std::span<const std::byte> payload) noexcept
{
	if (payload.empty()) {
		return false;
	}
	if (kind != ShaderArtifactKind::SpirV) {
		// Text has no header to check, and a DXIL container is only ever written
		// by the Windows toolchain this tree cannot exercise; being non-empty is
		// the whole check that is possible without a second parser.
		return true;
	}
	if (payload.size() % sizeof(std::uint32_t) != 0) {
		return false;
	}
	// Read the magic byte by byte: the file is little-endian, the host need not be.
	const std::uint32_t magic = static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(payload[0]))
			| (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(payload[1])) << 8)
			| (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(payload[2])) << 16)
			| (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(payload[3])) << 24);
	return magic == spirvMagic;
}

std::string ShaderId::toString() const
{
	std::string text;
	text.reserve(36);
	appendHex16(text, value.high);
	appendHex16(text, value.low);
	// Insert the UUID dashes from the front, so every later insertion index still
	// points at the same hexadecimal digit.
	for (const std::size_t position : { std::size_t(8), std::size_t(13), std::size_t(18), std::size_t(23) }) {
		text.insert(position, 1, '-');
	}
	return text;
}

std::optional<ShaderId> ShaderId::fromString(std::string_view text)
{
	std::uint64_t halves[2] = { 0, 0 };
	std::size_t digits = 0;
	for (const char character : text) {
		if (character == '-') {
			continue;
		}
		const unsigned value = hexValue(character);
		if (value > 15u || digits >= 32) {
			return std::nullopt;
		}
		halves[digits / 16] = (halves[digits / 16] << 4) | value;
		++digits;
	}
	if (digits != 32) {
		return std::nullopt;
	}
	ShaderId id;
	id.value.high = halves[0];
	id.value.low = halves[1];
	return id;
}

ShaderId computeShaderId(const ShaderCacheKey& key, std::string_view toolchainTag)
{
	Elv::Util::Fnv1a128 hasher;
	feedString(hasher, cacheFormatTag);
	feedString(hasher, toolchainTag);
	feedString(hasher, shaderSourceLanguageName(key.language));
	feedString(hasher, shaderStageName(key.stage));
	feedString(hasher, key.entryPoint);
	feedString(hasher, key.generateDebugInfo ? "debug" : "nodebug");
	if (key.generateDebugInfo) {
		// Only then does the name reach the module (`OpSource`/`OpLine`).
		feedString(hasher, key.debugName);
	}
	feedString(hasher, key.source);
	ShaderId id;
	id.value = hasher.finalize();
	return id;
}

ShaderCache::ShaderCache(ShaderCacheSettings settings)
	: settings_(std::move(settings))
{
	// One trailing separator would double up when a target directory is appended,
	// so it is removed here once instead of in every path builder.
	settings_.directory = std::string(trimSeparators(settings_.directory));
	if (settings_.directory.empty()) {
		// A separator-only (or empty) root means the root of the mounted tree.
		settings_.directory = "/";
	}
}

bool ShaderCache::enabled() const noexcept
{
	return settings_.iosys != nullptr && !settings_.directory.empty();
}

bool ShaderCache::readEnabled() const noexcept
{
	return enabled() && settings_.readEnabled;
}

bool ShaderCache::writeEnabled() const noexcept
{
	return enabled() && settings_.writeEnabled;
}

std::string ShaderCache::directoryFor(ShaderCacheTarget target) const
{
	std::string path = settings_.directory;
	if (path.empty() || path.back() != '/') {
		path.push_back('/');
	}
	path.append(shaderCacheTargetName(target));
	return path;
}

std::string ShaderCache::pathFor(const ShaderId& id, ShaderCacheTarget target, ShaderArtifactKind kind) const
{
	std::string path = directoryFor(target);
	path.push_back('/');
	path.append(id.toString());
	path.push_back('.');
	path.append(shaderArtifactKindExtension(kind));
	return path;
}

bool ShaderCache::load(const ShaderId& id, ShaderCacheTarget target, ShaderArtifactKind kind,
					   std::vector<std::byte>& payload)
{
	payload.clear();
	if (!readEnabled() || id.empty()) {
		++stats_.misses;
		return false;
	}
	const std::string directory = directoryFor(target);
	const auto started = std::chrono::steady_clock::now();
	bool directoryExists = false;
	try {
		directoryExists = settings_.iosys->isDirectory(directory.c_str());
	} catch (const std::exception&) {
		directoryExists = false;
	}
	if (!directoryExists) {
		// No directory means no entries, so the per-file probe is skipped. That
		// matters on a cold cache: a miss has to walk every mounted directory to
		// conclude the file is absent, and a mount can be a slow drive.
		stats_.ioNanos += elapsedNanos(started);
		++stats_.misses;
		return false;
	}
	const std::string path = pathFor(id, target, kind);
	Elv::Io::uDevice device;
	try {
		device = settings_.iosys->openUnique(path.c_str(), Elv::Io::Mode::READ);
	} catch (const std::exception&) {
		// A throwing I/O system is a miss, not a compile failure.
		device.reset();
	}
	if (!device || !device->isValid()) {
		stats_.ioNanos += elapsedNanos(started);
		++stats_.misses;
		return false;
	}
	std::vector<std::byte> bytes;
	try {
		device->readAllAsVector< std::byte >(bytes);
	} catch (const std::exception&) {
		bytes.clear();
	}
	stats_.ioNanos += elapsedNanos(started);
	if (!shaderArtifactIsValid(kind, bytes)) {
		// Kept on disk on purpose: store() overwrites it, and remove() is a no-op
		// on a read-only mount. The next compile heals the entry.
		++stats_.rejected;
		return false;
	}
	++stats_.hits;
	stats_.bytesRead += bytes.size();
	payload = std::move(bytes);
	return true;
}

bool ShaderCache::store(const ShaderId& id, ShaderCacheTarget target, ShaderArtifactKind kind,
						std::span<const std::byte> payload)
{
	if (!writeEnabled() || id.empty() || payload.empty()) {
		return false;
	}
	const std::string path = pathFor(id, target, kind);
	const auto started = std::chrono::steady_clock::now();
	bool written = false;
	try {
		if (ensureDirectory(directoryFor(target))) {
			const Elv::Io::uDevice device = settings_.iosys->openUnique(path.c_str(), Elv::Io::Mode::WRITE);
			if (device && device->isValid()) {
				const std::size_t bytes = device->write(payload.data(), 1, payload.size());
				device->flush();
				written = bytes == payload.size();
			}
		}
	} catch (const std::exception&) {
		written = false;
	}
	stats_.ioNanos += elapsedNanos(started);
	if (!written) {
		++stats_.storeFailures;
		return false;
	}
	++stats_.stores;
	stats_.bytesWritten += payload.size();
	return true;
}

bool ShaderCache::remove(const ShaderId& id, ShaderCacheTarget target, ShaderArtifactKind kind)
{
	if (!enabled() || id.empty()) {
		return false;
	}
	const std::string path = pathFor(id, target, kind);
	try {
		return settings_.iosys->exists(path.c_str()) && settings_.iosys->remove(path.c_str());
	} catch (const std::exception&) {
		return false;
	}
}

void ShaderCache::addCompileTime(std::chrono::nanoseconds elapsed) noexcept
{
	if (elapsed.count() > 0) {
		stats_.compileNanos += static_cast<std::uint64_t>(elapsed.count());
	}
}

bool ShaderCache::ensureDirectory(std::string_view path)
{
	if (!enabled() || path.empty()) {
		return false;
	}
	std::string current;
	// The I/O seam's mkdir is not documented to create parents (`PHYSFS_mkdir`
	// may, a plain filesystem does not), so every prefix is created in order.
	// A leading separator is kept so the created path reads like the one that is
	// asked for later.
	std::size_t index = 0;
	if (path.front() == '/' || path.front() == '\\') {
		current.push_back('/');
		++index;
	}
	while (index <= path.size()) {
		const std::size_t next = path.find_first_of("/\\", index);
		const std::size_t end = next == std::string_view::npos ? path.size() : next;
		if (end > index) {
			current.append(path.substr(index, end - index));
			if (current != "/" && !settings_.iosys->isDirectory(current.c_str())) {
				settings_.iosys->mkdir(current.c_str());
			}
			if (end < path.size()) {
				current.push_back('/');
			}
		}
		if (next == std::string_view::npos) {
			break;
		}
		index = next + 1;
	}
	const std::string full(path);
	return settings_.iosys->isDirectory(full.c_str());
}

} // namespace Gfx
} // namespace Lotte

