#include "VkPipelineCache.hpp"
#include <array>
#include <cstring>
#include <memory_resource>
#include <mutex>

namespace Vk {

namespace {

constexpr std::string_view kCacheTag = "kaldivk-pipeline-cache/1";

struct Binding {
	Elv::Io::System* iosys = nullptr;
	std::string directory;
	void (*log)(void* userData, const char* message) = nullptr;
	void* logUserData = nullptr;

	[[nodiscard]] bool active() const noexcept { return iosys != nullptr && !directory.empty(); }
};

std::mutex& storeMutex() noexcept
{
	static std::mutex mutex;
	return mutex;
}

Binding& binding() noexcept
{
	static Binding instance;
	return instance;
}

std::uint64_t gHits = 0;
std::uint64_t gMisses = 0;
std::uint64_t gStores = 0;

char hexDigit(unsigned value) noexcept
{
	return value < 10 ? static_cast<char>('0' + value) : static_cast<char>('a' + (value - 10));
}

void appendHex16(std::string& out, std::uint64_t value)
{
	char digits[16];
	for (int i = 15; i >= 0; --i) {
		digits[i] = hexDigit(static_cast<unsigned>(value & 0xFu));
		value >>= 4;
	}
	out.append(digits, sizeof(digits));
}

void feedWord(Elv::Util::Fnv1a128& hasher, std::uint32_t word) noexcept
{
	const std::uint8_t bytes[4] {
		static_cast<std::uint8_t>(word & 0xFFu),
		static_cast<std::uint8_t>((word >> 8) & 0xFFu),
		static_cast<std::uint8_t>((word >> 16) & 0xFFu),
		static_cast<std::uint8_t>((word >> 24) & 0xFFu)
	};
	hasher.update(std::as_bytes(std::span<const std::uint8_t>(bytes, 4)));
}

std::uint32_t readWord(const std::byte* data) noexcept
{
	return static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[0]))
		| (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[1])) << 8)
		| (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[2])) << 16)
		| (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[3])) << 24);
}

void writeWord(std::uint8_t* data, std::uint32_t value) noexcept
{
	data[0] = static_cast<std::uint8_t>(value & 0xFFu);
	data[1] = static_cast<std::uint8_t>((value >> 8) & 0xFFu);
	data[2] = static_cast<std::uint8_t>((value >> 16) & 0xFFu);
	data[3] = static_cast<std::uint8_t>((value >> 24) & 0xFFu);
}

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
		const std::size_t end = (next == std::string_view::npos) ? path.size() : next;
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

void reportLocked(const Binding& state, const char* message) noexcept
{
	if (state.log != nullptr && message != nullptr) {
		state.log(state.logUserData, message);
	}
}

} // namespace

std::string VkPipelineCacheKey::toString() const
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

void PipelineCacheStore::attach(Elv::Io::System* iosys, std::string_view directory,
								void (*log)(void* userData, const char* message),
								void* logUserData)
{
	std::lock_guard<std::mutex> lock(storeMutex());
	Binding& state = binding();
	state.iosys = iosys;
	state.directory = std::string(directory);
	state.log = log;
	state.logUserData = logUserData;
	while (state.directory.size() > 1
		&& (state.directory.back() == '/' || state.directory.back() == '\\')) {
		state.directory.pop_back();
	}
	reportLocked(state, state.active() ? "vulkan pipeline cache attached"
									   : "vulkan pipeline cache detached");
}

void PipelineCacheStore::detach() noexcept
{
	std::lock_guard<std::mutex> lock(storeMutex());
	binding().iosys = nullptr;
}

bool PipelineCacheStore::attached() noexcept
{
	std::lock_guard<std::mutex> lock(storeMutex());
	return binding().active();
}

void PipelineCacheStore::report(const char* message) noexcept
{
	std::lock_guard<std::mutex> lock(storeMutex());
	reportLocked(binding(), message);
}

VkPipelineCacheKey PipelineCacheStore::keyFor(const VkPhysicalDeviceProperties& properties) noexcept
{
	VkPipelineCacheKey key;
	try {
		Elv::Util::Fnv1a128 hasher;
		hasher.update(std::as_bytes(std::span<const char>(kCacheTag.data(), kCacheTag.size())));
		feedWord(hasher, properties.vendorID);
		feedWord(hasher, properties.deviceID);
		feedWord(hasher, properties.driverVersion);
		hasher.update(std::as_bytes(
			std::span<const uint8_t>(properties.pipelineCacheUUID, VK_UUID_SIZE)));
		key.value = hasher.finalize();
	} catch (...) {
		key.value = Elv::Util::Hash128 {};
	}
	return key;
}

std::string PipelineCacheStore::pathFor(const VkPipelineCacheKey& key)
{
	std::lock_guard<std::mutex> lock(storeMutex());
	const Binding& state = binding();
	if (!state.active() || key.empty()) {
		return {};
	}
	std::string path = state.directory;
	if (!path.empty() && path.back() != '/' && path.back() != '\\') {
		path.push_back('/');
	}
	path.append("vk/");
	path.append(key.toString());
	path.append(".bin");
	return path;
}

bool PipelineCacheStore::load(const VkPhysicalDeviceProperties& properties,
							  std::vector<std::uint8_t>& bytes)
{
	bytes.clear();
	std::lock_guard<std::mutex> lock(storeMutex());
	const Binding& state = binding();
	if (!state.active()) {
		return false;
	}

	const VkPipelineCacheKey key = keyFor(properties);
	if (key.empty()) {
		++gMisses;
		return false;
	}

	std::string dir = state.directory;
	if (!dir.empty() && dir.back() != '/' && dir.back() != '\\') {
		dir.push_back('/');
	}
	dir.append("vk");
	if (!state.iosys->isDirectory(dir.c_str())) {
		++gMisses;
		return false;
	}

	std::string path = dir;
	path.push_back('/');
	path.append(key.toString());
	path.append(".bin");
	if (!state.iosys->exists(path.c_str())) {
		++gMisses;
		return false;
	}

	try {
		auto dev = state.iosys->openUnique(
			path.c_str(), Elv::Io::Mode::READ, std::pmr::get_default_resource());
		if (!dev || !dev->isValid()) {
			++gMisses;
			return false;
		}
		const std::size_t fileSize = dev->size();
		if (fileSize < kHeaderSize) {
			++gMisses;
			return false;
		}
		std::vector<std::byte> raw(fileSize);
		if (dev->read(raw.data(), 1u, fileSize) != fileSize) {
			++gMisses;
			return false;
		}
		if (std::memcmp(raw.data(), kEntryMagic, sizeof(kEntryMagic)) != 0) {
			++gMisses;
			return false;
		}
		const std::uint32_t version = readWord(raw.data() + 4);
		const std::uint32_t vendorId = readWord(raw.data() + 8);
		const std::uint32_t deviceId = readWord(raw.data() + 12);
		const std::uint32_t blobSize = readWord(raw.data() + 16);
		if (version != kEntryVersion
			|| vendorId != properties.vendorID
			|| deviceId != properties.deviceID
			|| blobSize != fileSize - kHeaderSize) {
			++gMisses;
			return false;
		}
		bytes.resize(blobSize);
		if (blobSize > 0) {
			std::memcpy(bytes.data(), raw.data() + kHeaderSize, blobSize);
		}
		++gHits;
		reportLocked(state, "vulkan pipeline cache served from disk");
		return true;
	} catch (...) {
		bytes.clear();
		++gMisses;
		return false;
	}
}

bool PipelineCacheStore::store(const VkPhysicalDeviceProperties& properties,
							   std::span<const std::uint8_t> bytes)
{
	if (bytes.empty()) {
		return false;
	}
	std::lock_guard<std::mutex> lock(storeMutex());
	const Binding& state = binding();
	if (!state.active()) {
		return false;
	}

	const VkPipelineCacheKey key = keyFor(properties);
	if (key.empty()) {
		return false;
	}

	std::string dir = state.directory;
	if (!dir.empty() && dir.back() != '/' && dir.back() != '\\') {
		dir.push_back('/');
	}
	dir.append("vk");
	if (!ensureDirectory(*state.iosys, dir)) {
		return false;
	}

	std::string path = dir;
	path.push_back('/');
	path.append(key.toString());
	path.append(".bin");

	try {
		auto dev = state.iosys->openUnique(
			path.c_str(), Elv::Io::Mode::WRITE, std::pmr::get_default_resource());
		if (!dev || !dev->isValid()) {
			return false;
		}
		std::array<std::uint8_t, kHeaderSize> header {};
		std::memcpy(header.data(), kEntryMagic, sizeof(kEntryMagic));
		writeWord(header.data() + 4, kEntryVersion);
		writeWord(header.data() + 8, properties.vendorID);
		writeWord(header.data() + 12, properties.deviceID);
		writeWord(header.data() + 16, static_cast<std::uint32_t>(bytes.size()));

		if (dev->write(header.data(), 1u, header.size()) != header.size()) {
			return false;
		}
		if (dev->write(bytes.data(), 1u, bytes.size()) != bytes.size()) {
			return false;
		}
		(void)dev->flush();
		++gStores;
		reportLocked(state, "vulkan pipeline cache stored to disk");
		return true;
	} catch (...) {
		return false;
	}
}

std::uint64_t PipelineCacheStore::hits() noexcept
{
	std::lock_guard<std::mutex> lock(storeMutex());
	return gHits;
}

std::uint64_t PipelineCacheStore::misses() noexcept
{
	std::lock_guard<std::mutex> lock(storeMutex());
	return gMisses;
}

std::uint64_t PipelineCacheStore::stores() noexcept
{
	std::lock_guard<std::mutex> lock(storeMutex());
	return gStores;
}

void PipelineCacheStore::resetCounters() noexcept
{
	std::lock_guard<std::mutex> lock(storeMutex());
	gHits = 0;
	gMisses = 0;
	gStores = 0;
}

} // namespace Vk
