/**
 * @file GlProgramCache.cpp
 * @brief Implements the driver-program store declared in GlProgramCache.hpp.
 *
 * Everything here is deliberately defensive: a cache that cannot read, cannot write
 * or holds nonsense must leave pipeline creation exactly as it would have been.
 */
#include "GlProgramCache.hpp"
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Elvavena/Util/Serialization/ElvEndianness.hpp>
#if KALDIGL_IS_GLES
#include <glad/gles2.h>
#else
#include <glad/gl.h>
#endif
#include <array>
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
	std::uint32_t length = static_cast<std::uint32_t>(text.size());
	Elv::Util::convert_endian<Elv::Util::Endian::Native, Elv::Util::Endian::Little>(length);
	hasher.update(std::as_bytes(std::span<const std::uint32_t>(&length, 1)));
	hasher.update(std::as_bytes(std::span<const char>(text.data(), text.size())));
}

/** @brief Folds one 32-bit word, little-endian, into a key hash. */
void feedWord(Elv::Util::Fnv1a128& hasher, std::uint32_t word)
{
	Elv::Util::convert_endian<Elv::Util::Endian::Native, Elv::Util::Endian::Little>(word);
	hasher.update(std::as_bytes(std::span<const std::uint32_t>(&word, 1)));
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
		const std::size_t fileSize = device->size();
		if (fileSize <= headerSize) {
			++missCount;
			return false;
		}
		Elv::Io::DataStream<Elv::Util::Endian::Little> stream(*device);
		std::array<char, 4> magic {};
		std::uint32_t version = 0;
		std::uint32_t format = 0;
		std::uint32_t declared = 0;
		stream >> magic >> version >> format >> declared;
		if (device->tell() != static_cast<long>(headerSize)
				|| std::memcmp(magic.data(), entryMagic, 4) != 0
				|| version != entryVersion
				|| declared == 0
				|| headerSize + declared != fileSize) {
			++missCount;
			return false;
		}
		bytes.resize(declared);
		if (device->read(bytes.data(), 1, declared) != declared) {
			bytes.clear();
			++missCount;
			return false;
		}
		binaryFormat = format;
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
				std::array<char, 4> magic {};
				std::memcpy(magic.data(), entryMagic, 4);
				Elv::Io::DataStream<Elv::Util::Endian::Little> stream(*device);
				stream << magic << entryVersion << binaryFormat
					   << static_cast<std::uint32_t>(bytes.size());
				const bool headerOk = device->tell() == static_cast<long>(headerSize);
				const std::size_t done = headerOk ? device->write(bytes.data(), 1, bytes.size()) : 0;
				device->flush();
				written = headerOk && done == bytes.size();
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
