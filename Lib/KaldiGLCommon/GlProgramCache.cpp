/**
 * @file GlProgramCache.cpp
 * @brief Implements the driver-program store declared in GlProgramCache.hpp.
 *
 * Everything here is deliberately defensive: a cache that cannot read, cannot write
 * or holds nonsense must leave pipeline creation exactly as it would have been.
 */
#include "GlProgramCache.hpp"
#if KALDIGL_IS_GLES
#include <glad/gles2.h>
#else
#include <glad/gl.h>
#endif
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace KALDIGL_NS {

namespace {

/** @brief Identity of the key layout; a change invalidates every entry. */
constexpr std::string_view cacheTag = "kaldigl-program-cache/1";

/** @brief Version written into the entry header. */
constexpr std::uint32_t entryVersion = 1;

/** @brief Entry magic: `KGLP`. */
constexpr std::uint8_t entryMagic[4] = { 'K', 'G', 'L', 'P' };

/** @brief Bytes of header in front of the driver blob. */
constexpr std::size_t headerSize = 16;

/** @brief The host's binding and the counters it does not see. */
struct Binding {
	Elv::Io::System* iosys = nullptr;
	std::string directory;
	void (*log)(void* userData, const char* message) = nullptr;
	void* logUserData = nullptr;

	/** @brief True when a store is installed and usable. */
	[[nodiscard]] bool active() const noexcept { return iosys != nullptr && !directory.empty(); }
};

/** @brief The one binding a loaded backend library has. */
Binding& binding() noexcept
{
	static Binding instance;
	return instance;
}

std::uint64_t hitCount = 0;   ///< Entries served.
std::uint64_t missCount = 0;  ///< Lookups that had to compile.
std::uint64_t storeCount = 0; ///< Entries written.

/** @brief Lower-case hexadecimal digit of a 0..15 value. */
char hexDigit(unsigned value) noexcept
{
	return value < 10 ? static_cast<char>('0' + value) : static_cast<char>('a' + (value - 10));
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

/** @brief Folds a length-prefixed string into a key hash. */
void feedString(Elv::Util::Fnv1a128& hasher, std::string_view text)
{
	const std::uint32_t length = static_cast<std::uint32_t>(text.size());
	const std::uint8_t header[4] {
		static_cast<std::uint8_t>(length & 0xFFu),
		static_cast<std::uint8_t>((length >> 8) & 0xFFu),
		static_cast<std::uint8_t>((length >> 16) & 0xFFu),
		static_cast<std::uint8_t>((length >> 24) & 0xFFu)
	};
	hasher.update(std::as_bytes(std::span<const std::uint8_t>(header, 4)));
	hasher.update(std::as_bytes(std::span<const char>(text.data(), text.size())));
}

/** @brief Folds one 32-bit word, little-endian, into a key hash. */
void feedWord(Elv::Util::Fnv1a128& hasher, std::uint32_t word)
{
	const std::uint8_t bytes[4] {
		static_cast<std::uint8_t>(word & 0xFFu),
		static_cast<std::uint8_t>((word >> 8) & 0xFFu),
		static_cast<std::uint8_t>((word >> 16) & 0xFFu),
		static_cast<std::uint8_t>((word >> 24) & 0xFFu)
	};
	hasher.update(std::as_bytes(std::span<const std::uint8_t>(bytes, 4)));
}

/** @brief Reads a little-endian 32-bit word out of a byte buffer. */
std::uint32_t readWord(const std::vector<std::byte>& bytes, std::size_t offset) noexcept
{
	return static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset]))
		 | (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset + 1])) << 8)
		 | (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset + 2])) << 16)
		 | (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset + 3])) << 24);
}

/** @brief Writes a little-endian 32-bit word into a byte buffer. */
void writeWord(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint32_t value) noexcept
{
	bytes[offset] = static_cast<std::uint8_t>(value & 0xFFu);
	bytes[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xFFu);
	bytes[offset + 2] = static_cast<std::uint8_t>((value >> 16) & 0xFFu);
	bytes[offset + 3] = static_cast<std::uint8_t>((value >> 24) & 0xFFu);
}

/** @brief The dialect subdirectory this library writes into. */
std::string_view targetName() noexcept
{
#if KALDIGL_IS_GLES
	return "gles";
#else
	return "gl";
#endif
}

/**
 * @brief Creates a directory and its missing parents.
 * @param iosys Store to create it in.
 * @param path Virtual path to create.
 * @return True when the directory exists afterwards.
 */
bool ensureDirectory(Elv::Io::System& iosys, std::string_view path)
{
	if (path.empty()) {
		return false;
	}
	std::string current;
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
			if (current != "/" && !iosys.isDirectory(current.c_str())) {
				iosys.mkdir(current.c_str());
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
	return iosys.isDirectory(full.c_str());
}

} // namespace

std::string GlProgramKey::toString() const
{
	std::string text;
	text.reserve(36);
	appendHex16(text, value.high);
	appendHex16(text, value.low);
	for (const std::size_t position : { std::size_t(8), std::size_t(13), std::size_t(18), std::size_t(23) }) {
		text.insert(position, 1, '-');
	}
	return text;
}

void ProgramCache::attach(Elv::Io::System* iosys, std::string_view directory,
						 void (*log)(void* userData, const char* message), void* logUserData)
{
	Binding& state = binding();
	state.iosys = iosys;
	state.directory = std::string(directory);
	state.log = log;
	state.logUserData = logUserData;
	while (state.directory.size() > 1
			&& (state.directory.back() == '/' || state.directory.back() == '\\')) {
		state.directory.pop_back();
	}
	report(state.active() ? "linked-program cache attached" : "linked-program cache detached");
}

void ProgramCache::detach() noexcept
{
	binding().iosys = nullptr;
}

bool ProgramCache::attached() noexcept
{
	return binding().active();
}

void ProgramCache::report(const char* message) noexcept
{
	const Binding& state = binding();
	if (state.log != nullptr && message != nullptr) {
		state.log(state.logUserData, message);
	}
}

std::uint64_t ProgramCache::hits() noexcept
{
	return hitCount;
}

std::uint64_t ProgramCache::misses() noexcept
{
	return missCount;
}

std::uint64_t ProgramCache::stores() noexcept
{
	return storeCount;
}

GlProgramKey ProgramCache::keyFor(const Kld::ShaderBinaryDescriptor* binaries, std::uint32_t count) noexcept
{
	GlProgramKey key;
	if (!attached() || binaries == nullptr || count == 0) {
		return key;
	}
	try {
		Elv::Util::Fnv1a128 hasher;
		feedString(hasher, cacheTag);
		feedString(hasher, targetName());
		// A program binary belongs to one driver on one GPU: mixing the identity in
		// is what keeps a copied cache directory from serving a foreign blob.
		const auto driver = [](GLenum name) -> std::string_view {
			const GLubyte* text = glGetString(name);
			return text != nullptr ? std::string_view(reinterpret_cast<const char*>(text))
								   : std::string_view();
		};
		feedString(hasher, driver(GL_VENDOR));
		feedString(hasher, driver(GL_RENDERER));
		feedString(hasher, driver(GL_VERSION));
		for (std::uint32_t index = 0; index < count; ++index) {
			const Kld::ShaderBinaryDescriptor& binary = binaries[index];
			feedWord(hasher, static_cast<std::uint32_t>(binary.stage));
			feedWord(hasher, static_cast<std::uint32_t>(binary.wordCount));
			hasher.update(std::as_bytes(std::span<const std::uint32_t>(binary.spirv, binary.wordCount)));
		}
		key.value = hasher.finalize();
	} catch (...) {
		key.value = Elv::Util::Hash128 {};
	}
	return key;
}

std::string ProgramCache::pathFor(const GlProgramKey& key)
{
	const Binding& state = binding();
	if (!state.active() || key.empty()) {
		return {};
	}
	std::string path = state.directory;
	if (path.back() != '/') {
		path.push_back('/');
	}
	path.append(targetName());
	path.push_back('/');
	path.append(key.toString());
	path.append(".bin");
	return path;
}

bool ProgramCache::load(const GlProgramKey& key, std::uint32_t& binaryFormat,
						std::vector<std::uint8_t>& bytes)
{
	bytes.clear();
	if (!attached() || key.empty()) {
		++missCount;
		return false;
	}
	Elv::Io::System* iosys = binding().iosys;
	const std::string path = pathFor(key);
	const std::string directory = path.substr(0, path.find_last_of('/'));
	try {
		// No directory means no entries: skip the probe, which on a PhysFS search
		// path that reaches a slow mount is the expensive part.
		if (!iosys->isDirectory(directory.c_str())) {
			++missCount;
			return false;
		}
		const Elv::Io::uDevice device = iosys->openUnique(path.c_str(), Elv::Io::Mode::READ);
		if (!device || !device->isValid()) {
			++missCount;
			return false;
		}
		std::vector<std::byte> raw;
		device->readAllAsVector(raw);
		if (raw.size() <= headerSize || std::memcmp(raw.data(), entryMagic, 4) != 0
				|| readWord(raw, 4) != entryVersion) {
			++missCount;
			return false;
		}
		const std::uint32_t declared = readWord(raw, 12);
		if (declared == 0 || headerSize + declared != raw.size()) {
			++missCount;
			return false;
		}
		binaryFormat = readWord(raw, 8);
		bytes.resize(declared);
		std::memcpy(bytes.data(), raw.data() + headerSize, declared);
	} catch (const std::exception&) {
		++missCount;
		return false;
	}
	++hitCount;
	return true;
}

bool ProgramCache::store(const GlProgramKey& key, std::uint32_t binaryFormat,
						 std::span<const std::uint8_t> bytes)
{
	if (!attached() || key.empty() || bytes.empty()) {
		return false;
	}
	Elv::Io::System* iosys = binding().iosys;
	const std::string path = pathFor(key);
	const std::string directory = path.substr(0, path.find_last_of('/'));
	bool written = false;
	try {
		if (ensureDirectory(*iosys, directory)) {
			const Elv::Io::uDevice device = iosys->openUnique(path.c_str(), Elv::Io::Mode::WRITE);
			if (device && device->isValid()) {
				std::vector<std::uint8_t> blob(headerSize + bytes.size());
				std::memcpy(blob.data(), entryMagic, 4);
				writeWord(blob, 4, entryVersion);
				writeWord(blob, 8, binaryFormat);
				writeWord(blob, 12, static_cast<std::uint32_t>(bytes.size()));
				std::memcpy(blob.data() + headerSize, bytes.data(), bytes.size());
				const std::size_t done = device->write(blob.data(), 1, blob.size());
				device->flush();
				written = done == blob.size();
			}
		}
	} catch (const std::exception&) {
		written = false;
	}
	if (written) {
		++storeCount;
	}
	return written;
}

} // namespace KALDIGL_NS
