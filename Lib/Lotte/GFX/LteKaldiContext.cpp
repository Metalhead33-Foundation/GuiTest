#include "LteKaldiContext.hpp"
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>
#include <Kaldi/KaldiOperation.hpp>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>
#if defined(_WIN32)
#include <windows.h>
#elif defined(__unix__) || defined(__unix) || defined(__APPLE__)
#include <dlfcn.h>
#endif

namespace {

/**
 * @brief Links @p name in @p library, or throws with the library that lacked it.
 *
 * `DynamicLibrary::link()` returns null for every symbol when the library itself
 * failed to load, so the same check covers "wrong path" and "wrong backend".
 */
template <typename T>
T requireSymbol(const Elv::Util::DynamicLibrary& library, const char* name,
		const std::string& path)
{
	// `sym` is non-const because dlsym/GetProcAddress hand out mutable addresses.
	auto* mutableLibrary = const_cast<Elv::Util::DynamicLibrary*>(&library);
	const T symbol = mutableLibrary->sym<T>(name);
	if (symbol == nullptr) {
		throw std::runtime_error("KaldiContext: '" + path + "' does not export " + name);
	}
	return symbol;
}

} // namespace

namespace Lotte {
namespace Gfx {

KaldiContext::KaldiContext(const Kld::SystemWindowInfo& window, std::uint16_t width,
			   std::uint16_t height, const KaldiContextSettings& settings)
	: commands_(), resources_(commands_)
{
	clearColor_[0] = settings.clearColor[0];
	clearColor_[1] = settings.clearColor[1];
	clearColor_[2] = settings.clearColor[2];
	clearColor_[3] = settings.clearColor[3];

	library_ = std::make_unique<Elv::Util::DynamicLibrary>(settings.backendLibrary);
	const MhCreateRenderingDevice createDevice =
		library_->sym<MhCreateRenderingDevice>("kld_create_rendering_device");
	if (createDevice == nullptr) {
		throw std::runtime_error("KaldiContext: could not load the backend library '" +
					 settings.backendLibrary + "'");
	}
	destroyDevice_ = requireSymbol<MhDestroyRenderingDevice>(*library_,
						"kld_destroy_rendering_device",
						settings.backendLibrary);
	getLastError_ = requireSymbol<MhGetLastError>(*library_, "kld_get_last_error_message",
						      settings.backendLibrary);
	if (const MhGetRendererName getName = library_->sym<MhGetRendererName>("kld_get_renderer_name")) {
		if (const char* name = getName()) {
			rendererName_ = name;
		}
	}
	if (const MhGetVersion getVersion = library_->sym<MhGetVersion>("kld_get_version")) {
		if (const char* version = getVersion()) {
			backendVersion_ = version;
		}
	}
	MhRenderingDeviceCreationInfo creation {};
	creation.width = width;
	creation.height = height;
	creation.tenBitOutput = settings.tenBitOutput;
	handle_ = createDevice(&window, &creation);
	if (handle_ == nullptr) {
		std::string message = "KaldiContext: '" + settings.backendLibrary +
			"' could not create a rendering device";
		const char* backendMessage = getLastError_ != nullptr ? getLastError_() : nullptr;
		if (backendMessage != nullptr) {
			message += ": ";
			message += backendMessage;
		}
		throw std::runtime_error(message);
	}
	// `MhRenderingDevice_t*` wraps the backend's `Kld::Device*`; every backend's
	// device derives from it single-inherited, so the cast is the identity.
	device_ = reinterpret_cast<Kld::Device*>(handle_);
	capabilities_ = device_->capabilities();
	// Optional: a backend that links shaders itself accepts the host's artefact
	// store here. It is probed rather than required, so every backend that does not
	// have one keeps loading unchanged.
	if (const MhAttachShaderCache attachCache =
				library_->sym<MhAttachShaderCache>("kld_attach_shader_cache")) {
		if (settings.shaderCacheSystem != nullptr) {
			MhShaderCacheBinding binding {};
			binding.ioSystem = settings.shaderCacheSystem;
			binding.directory = settings.shaderCacheDirectory.c_str();
			binding.log = settings.shaderCacheLog;
			binding.logUserData = settings.shaderCacheLogUserData;
			attachedShaderCache_ = attachCache(&binding) != 0;
		}
	}
	// Creation commands recorded before the first frame still have to reach the
	// backend, so the factory needs the device immediately.
	resources_.setDevice(device_);
}

KaldiContext::~KaldiContext()
{
	// The device (and its virtual table) lives inside the library, so it has to go
	// first; `library_` unloads afterwards, when the member is destroyed.
	if (destroyDevice_ != nullptr && handle_ != nullptr) {
		destroyDevice_(handle_);
	}
	handle_ = nullptr;
	device_ = nullptr;
}

std::string KaldiContext::halVersionName() const
{
	const Kld::HalVersion version = capabilities_.version;
	return std::to_string(version.major) + "." + std::to_string(version.minor) + "." +
		std::to_string(version.patch);
}

void KaldiContext::setClearColor(const float (&color)[4]) noexcept
{
	clearColor_[0] = color[0];
	clearColor_[1] = color[1];
	clearColor_[2] = color[2];
	clearColor_[3] = color[3];
}

Kld::HalStatus KaldiContext::beginFrame()
{
	if (device_ == nullptr) {
		return { Kld::HalStatusCode::InitializationFailed,
			 "KaldiContext: the device was not created" };
	}
	KldOopDetail::beginFrame(commands_);
	const Kld::OpClearColorAttachment clearCommand {
		Kld::DefaultFramebuffer, 0,
		{ clearColor_[0], clearColor_[1], clearColor_[2], clearColor_[3] }
	};
	commands_.push({ Kld::Opcode::ClearColorAttachment,
			 { .opClearColorAttachment = clearCommand } });
	return Kld::HalOk;
}

Kld::HalStatus KaldiContext::endFrame()
{
	if (device_ == nullptr) {
		return { Kld::HalStatusCode::InitializationFailed,
			 "KaldiContext: the device was not created" };
	}
	KldOopDetail::endFrame(commands_);
	KldOopDetail::present(commands_);
	return resources_.submit();
}

Kld::HalStatus KaldiContext::submit()
{
	if (device_ == nullptr) {
		return { Kld::HalStatusCode::InitializationFailed,
			 "KaldiContext: the device was not created" };
	}
	return resources_.submit();
}

Kld::HalStatus KaldiContext::resizeSwapchain(std::uint16_t width, std::uint16_t height)
{
	if (device_ == nullptr) {
		return { Kld::HalStatusCode::InitializationFailed,
			 "KaldiContext: the device was not created" };
	}
	if (width == 0 || height == 0) {
		return { Kld::HalStatusCode::InvalidCommand,
			 "KaldiContext: a swapchain cannot be zero-sized" };
	}
	// The same command the facade's `resizeSwapchain` records; pushed here because the dispatcher
	// helpers are a class template and this context owns the concrete buffer, not a dispatcher.
	const Kld::OpResizeSwapchain resize { Kld::DefaultSwapchain, width, height, nullptr, 0u };
	commands_.push({ Kld::Opcode::ResizeSwapchain, { .opResizeSwapchain = resize } });
	return resources_.submit();
}

namespace {

bool symbolBelongsToPath(const void* address, const std::filesystem::path& targetPath) noexcept
{
	if (address == nullptr) {
		return false;
	}
#if defined(_WIN32)
	HMODULE mod = nullptr;
	if (!GetModuleHandleExA(
			GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			reinterpret_cast<LPCSTR>(address), &mod) || mod == nullptr) {
		return false;
	}
	char buffer[MAX_PATH] = {};
	const DWORD len = GetModuleFileNameA(mod, buffer, MAX_PATH);
	if (len == 0 || len >= MAX_PATH) {
		return false;
	}
	std::error_code ec;
	return std::filesystem::equivalent(std::filesystem::path(std::string(buffer, len)),
									   targetPath, ec) && !ec;
#elif defined(__unix__) || defined(__unix) || defined(__APPLE__)
	Dl_info info {};
	if (dladdr(address, &info) == 0 || info.dli_fname == nullptr) {
		return false;
	}
	std::error_code ec;
	return std::filesystem::equivalent(std::filesystem::path(info.dli_fname), targetPath, ec)
		&& !ec;
#else
	(void)targetPath;
	return true;
#endif
}

std::string_view platformSharedLibraryExtension() noexcept
{
#if defined(_WIN32)
	return ".dll";
#elif defined(__APPLE__)
	return ".dylib";
#else
	return ".so";
#endif
}

#if !defined(_WIN32) && !defined(__APPLE__)
constexpr std::uint64_t kMaxProbeTableBytes = 64u * 1024u * 1024u;
constexpr std::uint16_t kElfTypeDyn = 3u;
constexpr std::uint32_t kElfShStrtab = 3u;
constexpr std::uint32_t kElfShDynsym = 11u;

bool cStringAtEquals(const std::vector<char>& strtab, std::uint32_t offset, std::string_view expected) noexcept
{
	if (offset >= strtab.size()) {
		return false;
	}
	const std::size_t maxLen = strtab.size() - offset;
	if (expected.size() >= maxLen) {
		return false;
	}
	return std::memcmp(strtab.data() + offset, expected.data(), expected.size()) == 0
		&& strtab[offset + expected.size()] == '\0';
}

template <Elv::Util::Endian Endian>
bool elfDeclaresKaldiExports(std::ifstream& file, std::uint64_t fileSize,
	const std::array<std::byte, 64>& header, bool is64)
{
	Euph::Io::ConstBufferDevice headerDev(std::span<const std::byte>(header.data(), header.size()));
	Elv::Io::DataStream<Endian> hs(headerDev);

	std::uint16_t eType = 0;
	if (headerDev.seek(16, Elv::Io::SeekOrigin::SET) != 0) {
		return false;
	}
	hs >> eType;
	if (eType != kElfTypeDyn) {
		return false;
	}

	std::uint64_t shOff = 0;
	std::uint16_t shEntSize = 0;
	std::uint16_t shNum = 0;
	if (is64) {
		if (headerDev.seek(40, Elv::Io::SeekOrigin::SET) != 0) {
			return false;
		}
		hs >> shOff;
		if (headerDev.seek(58, Elv::Io::SeekOrigin::SET) != 0) {
			return false;
		}
		hs >> shEntSize >> shNum;
	} else {
		std::uint32_t shOff32 = 0;
		if (headerDev.seek(32, Elv::Io::SeekOrigin::SET) != 0) {
			return false;
		}
		hs >> shOff32;
		shOff = shOff32;
		if (headerDev.seek(46, Elv::Io::SeekOrigin::SET) != 0) {
			return false;
		}
		hs >> shEntSize >> shNum;
	}

	const std::uint16_t minShEntSize = is64 ? 64u : 40u;
	if (shNum == 0u || shNum > 4096u || shEntSize < minShEntSize) {
		return false;
	}
	const std::uint64_t shBytes = std::uint64_t(shEntSize) * std::uint64_t(shNum);
	if (shBytes > kMaxProbeTableBytes || shOff > fileSize || shBytes > fileSize - shOff) {
		return false;
	}

	std::vector<std::byte> shTable(static_cast<std::size_t>(shBytes));
	file.seekg(static_cast<std::streamoff>(shOff), std::ios::beg);
	if (!file.read(reinterpret_cast<char*>(shTable.data()), static_cast<std::streamsize>(shBytes))) {
		return false;
	}

	struct SectionInfo {
		std::uint32_t type = 0;
		std::uint64_t offset = 0;
		std::uint64_t size = 0;
		std::uint32_t link = 0;
		std::uint64_t entSize = 0;
	};
	const auto readSection = [&](std::uint32_t index, SectionInfo& out) -> bool {
		if (index >= shNum) {
			return false;
		}
		const std::size_t base = std::size_t(index) * std::size_t(shEntSize);
		Euph::Io::ConstBufferDevice dev(std::span<const std::byte>(shTable.data() + base, shEntSize));
		Elv::Io::DataStream<Endian> ds(dev);
		std::uint32_t name = 0;
		if (is64) {
			std::uint64_t flags = 0;
			std::uint64_t addr = 0;
			std::uint32_t info = 0;
			std::uint64_t align = 0;
			ds >> name >> out.type >> flags >> addr >> out.offset >> out.size
				>> out.link >> info >> align >> out.entSize;
		} else {
			std::uint32_t flags = 0;
			std::uint32_t addr = 0;
			std::uint32_t off32 = 0;
			std::uint32_t size32 = 0;
			std::uint32_t info = 0;
			std::uint32_t align = 0;
			std::uint32_t ent32 = 0;
			ds >> name >> out.type >> flags >> addr >> off32 >> size32
				>> out.link >> info >> align >> ent32;
			out.offset = off32;
			out.size = size32;
			out.entSize = ent32;
		}
		return true;
	};

	const std::uint64_t minSymEntSize = is64 ? 24u : 16u;
	for (std::uint32_t i = 0; i < shNum; ++i) {
		SectionInfo dynsym {};
		if (!readSection(i, dynsym) || dynsym.type != kElfShDynsym) {
			continue;
		}
		SectionInfo dynstr {};
		if (!readSection(dynsym.link, dynstr) || dynstr.type != kElfShStrtab) {
			continue;
		}
		const std::uint64_t symEntSize = dynsym.entSize >= minSymEntSize ? dynsym.entSize : minSymEntSize;
		if (dynsym.size > kMaxProbeTableBytes || dynstr.size > kMaxProbeTableBytes
			|| dynsym.offset > fileSize || dynsym.size > fileSize - dynsym.offset
			|| dynstr.offset > fileSize || dynstr.size > fileSize - dynstr.offset) {
			continue;
		}
		std::vector<std::byte> symBytes(static_cast<std::size_t>(dynsym.size));
		std::vector<char> strBytes(static_cast<std::size_t>(dynstr.size));
		file.seekg(static_cast<std::streamoff>(dynsym.offset), std::ios::beg);
		if (!file.read(reinterpret_cast<char*>(symBytes.data()), static_cast<std::streamsize>(dynsym.size))) {
			continue;
		}
		file.seekg(static_cast<std::streamoff>(dynstr.offset), std::ios::beg);
		if (!file.read(strBytes.data(), static_cast<std::streamsize>(dynstr.size))) {
			continue;
		}

		bool hasCreate = false;
		bool hasName = false;
		const std::uint64_t symCount = dynsym.size / symEntSize;
		for (std::uint64_t s = 0; s < symCount; ++s) {
			const std::size_t base = static_cast<std::size_t>(s * symEntSize);
			Euph::Io::ConstBufferDevice dev(
				std::span<const std::byte>(symBytes.data() + base, static_cast<std::size_t>(symEntSize)));
			Elv::Io::DataStream<Endian> ds(dev);
			std::uint32_t stName = 0;
			std::uint8_t stInfo = 0;
			std::uint16_t stShndx = 0;
			if (is64) {
				std::uint8_t stOther = 0;
				ds >> stName >> stInfo >> stOther >> stShndx;
			} else {
				std::uint32_t stValue = 0;
				std::uint32_t stSize = 0;
				std::uint8_t stOther = 0;
				ds >> stName >> stValue >> stSize >> stInfo >> stOther >> stShndx;
			}
			// Skip undefined imports and local-binding symbols.
			if (stShndx == 0u || (stInfo >> 4) == 0u) {
				continue;
			}
			if (cStringAtEquals(strBytes, stName, "kld_create_rendering_device")) {
				hasCreate = true;
			} else if (cStringAtEquals(strBytes, stName, "kld_get_renderer_name")) {
				hasName = true;
			}
			if (hasCreate && hasName) {
				return true;
			}
		}
	}
	return false;
}
#endif

bool fileDeclaresKaldiExports(const std::filesystem::path& path)
{
#if defined(_WIN32)
	std::error_code ec;
	const std::uint64_t fileSize = std::filesystem::file_size(path, ec);
	if (ec || fileSize < 64u) {
		return false;
	}
	std::ifstream file(path, std::ios::binary);
	if (!file) {
		return false;
	}
	std::array<std::byte, 64> dos {};
	if (!file.read(reinterpret_cast<char*>(dos.data()), static_cast<std::streamsize>(dos.size()))) {
		return false;
	}
	Euph::Io::ConstBufferDevice dosDev(std::span<const std::byte>(dos.data(), dos.size()));
	Elv::Io::DataStream<Elv::Util::Endian::Little> ds(dosDev);
	std::uint16_t mz = 0;
	ds >> mz;
	if (mz != 0x5A4Du) {
		return false;
	}
	std::uint32_t peOffset = 0;
	if (dosDev.seek(60, Elv::Io::SeekOrigin::SET) != 0) {
		return false;
	}
	ds >> peOffset;
	if (std::uint64_t(peOffset) + 24u > fileSize) {
		return false;
	}
	std::array<std::byte, 24> peHeader {};
	file.seekg(static_cast<std::streamoff>(peOffset), std::ios::beg);
	if (!file.read(reinterpret_cast<char*>(peHeader.data()), static_cast<std::streamsize>(peHeader.size()))) {
		return false;
	}
	Euph::Io::ConstBufferDevice peDev(std::span<const std::byte>(peHeader.data(), peHeader.size()));
	Elv::Io::DataStream<Elv::Util::Endian::Little> ps(peDev);
	std::uint32_t peSig = 0;
	std::uint16_t machine = 0;
	std::uint16_t numSections = 0;
	std::uint32_t timestamp = 0;
	std::uint32_t symPtr = 0;
	std::uint32_t numSyms = 0;
	std::uint16_t optSize = 0;
	std::uint16_t characteristics = 0;
	ps >> peSig >> machine >> numSections >> timestamp >> symPtr >> numSyms >> optSize >> characteristics;
	if (peSig != 0x00004550u || optSize < 96u || numSections == 0u || numSections > 256u) {
		return false;
	}
	const std::uint64_t optOffset = std::uint64_t(peOffset) + 24u;
	const std::uint64_t secOffset = optOffset + std::uint64_t(optSize);
	const std::uint64_t secBytes = std::uint64_t(numSections) * 40u;
	if (secOffset + secBytes > fileSize) {
		return false;
	}
	std::vector<std::byte> optBuf(optSize);
	file.seekg(static_cast<std::streamoff>(optOffset), std::ios::beg);
	if (!file.read(reinterpret_cast<char*>(optBuf.data()), static_cast<std::streamsize>(optSize))) {
		return false;
	}
	Euph::Io::ConstBufferDevice optDev(std::span<const std::byte>(optBuf.data(), optBuf.size()));
	Elv::Io::DataStream<Elv::Util::Endian::Little> os(optDev);
	std::uint16_t optMagic = 0;
	os >> optMagic;
	std::size_t exportDirOffset = 0;
	if (optMagic == 0x10Bu && optSize >= 104u) {
		exportDirOffset = 96u;
	} else if (optMagic == 0x20Bu && optSize >= 120u) {
		exportDirOffset = 112u;
	} else {
		return false;
	}
	std::uint32_t exportRva = 0;
	std::uint32_t exportSize = 0;
	if (optDev.seek(static_cast<long>(exportDirOffset), Elv::Io::SeekOrigin::SET) != 0) {
		return false;
	}
	os >> exportRva >> exportSize;
	if (exportRva == 0u || exportSize < 40u) {
		return false;
	}
	std::vector<std::byte> secBuf(static_cast<std::size_t>(secBytes));
	file.seekg(static_cast<std::streamoff>(secOffset), std::ios::beg);
	if (!file.read(reinterpret_cast<char*>(secBuf.data()), static_cast<std::streamsize>(secBytes))) {
		return false;
	}
	struct PeSection {
		std::uint32_t virtualSize = 0;
		std::uint32_t virtualAddress = 0;
		std::uint32_t rawSize = 0;
		std::uint32_t rawPtr = 0;
	};
	std::vector<PeSection> sections;
	sections.reserve(numSections);
	for (std::uint16_t i = 0; i < numSections; ++i) {
		const std::size_t base = std::size_t(i) * 40u;
		Euph::Io::ConstBufferDevice sdev(std::span<const std::byte>(secBuf.data() + base + 8u, 16u));
		Elv::Io::DataStream<Elv::Util::Endian::Little> ss(sdev);
		PeSection sec {};
		ss >> sec.virtualSize >> sec.virtualAddress >> sec.rawSize >> sec.rawPtr;
		sections.push_back(sec);
	}
	const auto rvaToOffset = [&](std::uint32_t rva, std::uint64_t& outOff) -> bool {
		for (const PeSection& sec : sections) {
			const std::uint32_t span = std::max(sec.virtualSize, sec.rawSize);
			if (rva >= sec.virtualAddress && rva - sec.virtualAddress < span) {
				const std::uint32_t delta = rva - sec.virtualAddress;
				if (delta >= sec.rawSize) {
					return false;
				}
				const std::uint64_t off = std::uint64_t(sec.rawPtr) + std::uint64_t(delta);
				if (off < fileSize) {
					outOff = off;
					return true;
				}
			}
		}
		return false;
	};
	std::uint64_t expOff = 0;
	if (!rvaToOffset(exportRva, expOff) || expOff + 40u > fileSize) {
		return false;
	}
	std::array<std::byte, 40> expBuf {};
	file.seekg(static_cast<std::streamoff>(expOff), std::ios::beg);
	if (!file.read(reinterpret_cast<char*>(expBuf.data()), static_cast<std::streamsize>(expBuf.size()))) {
		return false;
	}
	Euph::Io::ConstBufferDevice expDev(std::span<const std::byte>(expBuf.data(), expBuf.size()));
	Elv::Io::DataStream<Elv::Util::Endian::Little> es(expDev);
	std::uint32_t numNames = 0;
	std::uint32_t addrOfNamesRva = 0;
	if (expDev.seek(24, Elv::Io::SeekOrigin::SET) != 0) {
		return false;
	}
	es >> numNames;
	if (expDev.seek(32, Elv::Io::SeekOrigin::SET) != 0) {
		return false;
	}
	es >> addrOfNamesRva;
	if (numNames == 0u || numNames > 131072u) {
		return false;
	}
	std::uint64_t namesOff = 0;
	const std::uint64_t namesBytes = std::uint64_t(numNames) * 4u;
	if (!rvaToOffset(addrOfNamesRva, namesOff) || namesBytes > fileSize - namesOff) {
		return false;
	}
	std::vector<std::byte> nameRvas(static_cast<std::size_t>(namesBytes));
	file.seekg(static_cast<std::streamoff>(namesOff), std::ios::beg);
	if (!file.read(reinterpret_cast<char*>(nameRvas.data()), static_cast<std::streamsize>(namesBytes))) {
		return false;
	}
	Euph::Io::ConstBufferDevice nrDev(std::span<const std::byte>(nameRvas.data(), nameRvas.size()));
	Elv::Io::DataStream<Elv::Util::Endian::Little> ns(nrDev);
	bool hasCreate = false;
	bool hasName = false;
	std::array<char, 64> symName {};
	for (std::uint32_t i = 0; i < numNames; ++i) {
		std::uint32_t symRva = 0;
		ns >> symRva;
		std::uint64_t symOff = 0;
		if (!rvaToOffset(symRva, symOff)) {
			continue;
		}
		const std::size_t toRead = static_cast<std::size_t>(std::min<std::uint64_t>(symName.size(), fileSize - symOff));
		file.seekg(static_cast<std::streamoff>(symOff), std::ios::beg);
		if (!file.read(symName.data(), static_cast<std::streamsize>(toRead))) {
			continue;
		}
		symName[toRead - 1u] = '\0';
		const std::string_view name(symName.data());
		if (name == "kld_create_rendering_device") {
			hasCreate = true;
		} else if (name == "kld_get_renderer_name") {
			hasName = true;
		}
		if (hasCreate && hasName) {
			return true;
		}
	}
	return false;
#elif defined(__APPLE__)
	(void)path;
	return true;
#else
	std::error_code ec;
	const std::uint64_t fileSize = std::filesystem::file_size(path, ec);
	if (ec || fileSize < 64u) {
		return false;
	}
	std::ifstream file(path, std::ios::binary);
	if (!file) {
		return false;
	}
	std::array<std::byte, 64> header {};
	if (!file.read(reinterpret_cast<char*>(header.data()), static_cast<std::streamsize>(header.size()))) {
		return false;
	}
	const std::uint8_t mag0 = std::to_integer<std::uint8_t>(header[0]);
	const std::uint8_t mag1 = std::to_integer<std::uint8_t>(header[1]);
	const std::uint8_t mag2 = std::to_integer<std::uint8_t>(header[2]);
	const std::uint8_t mag3 = std::to_integer<std::uint8_t>(header[3]);
	if (mag0 != 0x7Fu || mag1 != 'E' || mag2 != 'L' || mag3 != 'F') {
		return false;
	}
	const std::uint8_t elfClass = std::to_integer<std::uint8_t>(header[4]);
	const std::uint8_t elfData = std::to_integer<std::uint8_t>(header[5]);
	if ((elfClass != 1u && elfClass != 2u) || (elfData != 1u && elfData != 2u)) {
		return false;
	}
	const bool is64 = (elfClass == 2u);
	if (elfData == 1u) {
		return elfDeclaresKaldiExports<Elv::Util::Endian::Little>(file, fileSize, header, is64);
	}
	return elfDeclaresKaldiExports<Elv::Util::Endian::Big>(file, fileSize, header, is64);
#endif
}

} // namespace

std::optional<KaldiBackendInfo> probeKaldiBackend(const std::string& path)
{
	if (path.empty()) {
		return std::nullopt;
	}
	std::error_code ec;
	const std::filesystem::path fsPath(path);
	if (!std::filesystem::is_regular_file(fsPath, ec) || ec) {
		return std::nullopt;
	}
	if (!fileDeclaresKaldiExports(fsPath)) {
		return std::nullopt;
	}
	Elv::Util::DynamicLibrary lib(path, true);
	if (!lib.isLoaded()) {
		return std::nullopt;
	}
	const auto createFn = lib.sym<MhCreateRenderingDevice>("kld_create_rendering_device");
	const auto destroyFn = lib.sym<MhDestroyRenderingDevice>("kld_destroy_rendering_device");
	const auto nameFn = lib.sym<MhGetRendererName>("kld_get_renderer_name");
	if (createFn == nullptr || destroyFn == nullptr || nameFn == nullptr) {
		return std::nullopt;
	}
	if (!symbolBelongsToPath(reinterpret_cast<const void*>(createFn), fsPath)
		|| !symbolBelongsToPath(reinterpret_cast<const void*>(nameFn), fsPath)) {
		return std::nullopt;
	}
	const char* rawName = nameFn();
	if (rawName == nullptr || rawName[0] == '\0') {
		return std::nullopt;
	}
	KaldiBackendInfo info;
	info.fileName = fsPath.filename().string();
	info.path = fsPath.string();
	info.rendererName = rawName;
	if (const auto versionFn = lib.sym<MhGetVersion>("kld_get_version")) {
		if (symbolBelongsToPath(reinterpret_cast<const void*>(versionFn), fsPath)) {
			if (const char* rawVersion = versionFn()) {
				info.version = rawVersion;
			}
		}
	}
	return info;
}

std::vector<KaldiBackendInfo> discoverKaldiBackends(const std::string& directory)
{
	const std::string rootDir = directory.empty() ? Elv::Util::executableDirectory() : directory;
	if (rootDir.empty()) {
		return {};
	}
	std::error_code ec;
	const std::filesystem::path dirPath(rootDir);
	if (!std::filesystem::is_directory(dirPath, ec) || ec) {
		return {};
	}
	const std::string_view suffix = platformSharedLibraryExtension();
	std::set<std::string> seenCanonical;
	std::set<std::string> seenFileNames;
	std::vector<KaldiBackendInfo> results;
	for (const std::filesystem::directory_entry& entry :
			std::filesystem::directory_iterator(dirPath,
				std::filesystem::directory_options::skip_permission_denied, ec)) {
		if (ec) {
			break;
		}
		std::error_code entryEc;
		if (!std::filesystem::is_regular_file(entry.path(), entryEc) || entryEc) {
			continue;
		}
		if (entry.path().extension().string() != suffix) {
			continue;
		}
		const std::string fileName = entry.path().filename().string();
		if (seenFileNames.contains(fileName)) {
			continue;
		}
		const std::filesystem::path canonical = std::filesystem::canonical(entry.path(), entryEc);
		if (!entryEc && !seenCanonical.insert(canonical.string()).second) {
			continue;
		}
		if (std::optional<KaldiBackendInfo> info = probeKaldiBackend(entry.path().string())) {
			seenFileNames.insert(info->fileName);
			results.push_back(std::move(*info));
		}
	}
	std::sort(results.begin(), results.end(),
		[](const KaldiBackendInfo& a, const KaldiBackendInfo& b) {
			if (a.rendererName != b.rendererName) {
				return a.rendererName < b.rendererName;
			}
			return a.fileName < b.fileName;
		});
	return results;
}

} // namespace Gfx
} // namespace Lotte
