#include <Lotte/GFX/LteShaderLibrary.hpp>
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Elvavena/Util/Serialization/ElvEndianness.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>
#include <cstddef>
#include <stdexcept>

namespace Lotte {
namespace Gfx {

namespace {

constexpr std::uint32_t kSpirvMagicLe = 0x07230203u;
constexpr std::uint32_t kSpirvMagicBe = 0x03022307u;
constexpr std::uint16_t kOpEntryPoint = 15u;
constexpr std::size_t kSpirvHeaderWords = 5u;

std::optional<Kld::ShaderStage> stageFromExecutionModel(std::uint32_t executionModel) noexcept
{
	switch (executionModel) {
	case 0u: return Kld::ShaderStage::Vertex;
	case 1u: return Kld::ShaderStage::TessControl;
	case 2u: return Kld::ShaderStage::TessEvaluation;
	case 3u: return Kld::ShaderStage::Geometry;
	case 4u: return Kld::ShaderStage::Fragment;
	case 5u: return Kld::ShaderStage::Compute;
	case 5267u:
	case 5364u: return Kld::ShaderStage::Mesh;
	case 5268u:
	case 5365u: return Kld::ShaderStage::Amplification;
	default: return std::nullopt;
	}
}

std::vector<std::uint32_t> decodeSpirvBytes(std::span<const std::byte> bytes,
											const char* contextLabel)
{
	if (bytes.size() < kSpirvHeaderWords * sizeof(std::uint32_t)) {
		throw std::runtime_error(std::string(contextLabel) + ": SPIR-V payload is too small ("
								 + std::to_string(bytes.size()) + " bytes)");
	}
	if ((bytes.size() % sizeof(std::uint32_t)) != 0u) {
		throw std::runtime_error(std::string(contextLabel)
								 + ": SPIR-V payload size is not a multiple of 4 bytes ("
								 + std::to_string(bytes.size()) + ")");
	}

	const std::size_t wordCount = bytes.size() / sizeof(std::uint32_t);
	Euph::Io::ConstBufferDevice dev(bytes);
	Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::ConstBufferDevice> stream(dev);

	std::uint32_t magic = 0u;
	stream >> magic;

	bool needsByteSwap = false;
	if (magic == kSpirvMagicLe) {
		needsByteSwap = false;
	} else if (magic == kSpirvMagicBe) {
		needsByteSwap = true;
		magic = kSpirvMagicLe;
	} else {
		throw std::runtime_error(std::string(contextLabel)
								 + ": invalid SPIR-V magic number");
	}

	std::vector<std::uint32_t> words;
	words.resize(wordCount);
	words[0] = magic;
	for (std::size_t i = 1u; i < wordCount; ++i) {
		std::uint32_t word = 0u;
		stream >> word;
		if (needsByteSwap) {
			Elv::Util::convert_endian<Elv::Util::Endian::Big, Elv::Util::Endian::Little>(word);
		}
		words[i] = word;
	}
	return words;
}

const EmbeddedShader* findInSpan(std::span<const EmbeddedShader> table, std::string_view name)
{
	for (const EmbeddedShader& shader : table) {
		if (shader.name != nullptr && name == shader.name) {
			return &shader;
		}
	}
	return nullptr;
}

} // namespace

std::optional<Kld::ShaderStage> detectSpirvStage(
	std::span<const std::uint32_t> words) noexcept
{
	if (words.size() < kSpirvHeaderWords || words[0] != kSpirvMagicLe) {
		return std::nullopt;
	}

	std::size_t offset = kSpirvHeaderWords;
	while (offset < words.size()) {
		const std::uint32_t first = words[offset];
		const std::uint32_t wordCount = first >> 16u;
		const std::uint16_t opcode = static_cast<std::uint16_t>(first & 0xFFFFu);
		if (wordCount == 0u || offset + wordCount > words.size()) {
			return std::nullopt;
		}
		if (opcode == kOpEntryPoint) {
			if (wordCount < 3u) {
				return std::nullopt;
			}
			return stageFromExecutionModel(words[offset + 1u]);
		}
		offset += wordCount;
	}
	return std::nullopt;
}

std::vector<std::uint32_t> loadSpirvWords(Elv::Io::Device& device)
{
	if (!device.isValid()) {
		throw std::runtime_error("loadSpirvWords: invalid input device");
	}
	const std::size_t fileSize = device.size();
	if (fileSize < kSpirvHeaderWords * sizeof(std::uint32_t)) {
		throw std::runtime_error("loadSpirvWords: SPIR-V file is too small ("
								 + std::to_string(fileSize) + " bytes)");
	}
	std::vector<std::byte> bytes(fileSize);
	const std::size_t readBytes = device.read(bytes.data(), 1u, fileSize);
	if (readBytes != fileSize) {
		throw std::runtime_error("loadSpirvWords: short read (" + std::to_string(readBytes)
								 + " of " + std::to_string(fileSize) + " bytes)");
	}
	return decodeSpirvBytes(bytes, "loadSpirvWords");
}

std::vector<std::uint32_t> loadSpirvWords(Elv::Io::System& io, std::string_view path)
{
	const std::string pathStr(path);
	Elv::Io::sDevice device = io.openShared(pathStr.c_str(), Elv::Io::Mode::READ);
	if (!device || !device->isValid()) {
		throw std::runtime_error("loadSpirvWords: cannot open shader '" + pathStr + "'");
	}
	return loadSpirvWords(*device);
}

ShaderBinary loadShaderBinary(Kld::ShaderStage stage, Elv::Io::Device& device)
{
	return ShaderBinary(stage, loadSpirvWords(device));
}

ShaderBinary loadShaderBinary(Kld::ShaderStage stage, Elv::Io::System& io, std::string_view path)
{
	return ShaderBinary(stage, loadSpirvWords(io, path));
}

ShaderBinary loadShaderBinary(Elv::Io::Device& device)
{
	std::vector<std::uint32_t> words = loadSpirvWords(device);
	const std::optional<Kld::ShaderStage> stage = detectSpirvStage(words);
	if (!stage) {
		throw std::runtime_error(
			"loadShaderBinary: could not infer shader stage from SPIR-V OpEntryPoint");
	}
	return ShaderBinary(*stage, std::move(words));
}

ShaderBinary loadShaderBinary(Elv::Io::System& io, std::string_view path)
{
	std::vector<std::uint32_t> words = loadSpirvWords(io, path);
	const std::optional<Kld::ShaderStage> stage = detectSpirvStage(words);
	if (!stage) {
		throw std::runtime_error("loadShaderBinary: could not infer shader stage for '"
								 + std::string(path) + "'");
	}
	return ShaderBinary(*stage, std::move(words));
}

bool ShaderLibrary::matchesStage(Kld::ShaderStage actual,
								 std::optional<Kld::ShaderStage> expected) noexcept
{
	return !expected.has_value() || actual == *expected;
}

std::string ShaderLibrary::joinPath(std::string_view prefix, std::string_view name)
{
	if (prefix.empty()) {
		return std::string(name);
	}
	if (name.empty()) {
		return std::string(prefix);
	}
	const bool prefixSlash = prefix.back() == '/';
	const bool nameSlash = name.front() == '/';
	std::string out;
	out.reserve(prefix.size() + name.size() + 1u);
	out.append(prefix);
	if (prefixSlash && nameSlash) {
		out.append(name.substr(1u));
	} else if (!prefixSlash && !nameSlash) {
		out.push_back('/');
		out.append(name);
	} else {
		out.append(name);
	}
	return out;
}

void ShaderLibrary::registerShader(std::string name, ShaderBinary binary)
{
	std::lock_guard<std::mutex> lock(mutex_);
	memoryShaders_[std::move(name)] = std::move(binary);
}

void ShaderLibrary::registerShader(std::string name, Kld::ShaderStage stage,
								   std::span<const std::uint32_t> words)
{
	registerShader(std::move(name), ShaderBinary(stage, words));
}

void ShaderLibrary::registerEmbeddedTable(std::span<const EmbeddedShader> table)
{
	std::lock_guard<std::mutex> lock(mutex_);
	embeddedTables_.push_back(table);
}

void ShaderLibrary::addFileSystem(Elv::Io::System& io, std::string searchPrefix,
								  std::string defaultExtension)
{
	std::lock_guard<std::mutex> lock(mutex_);
	fileSystems_.push_back(FileSystemMount { &io, std::move(searchPrefix),
											 std::move(defaultExtension) });
}

void ShaderLibrary::setIncludeBuiltinEmbedded(bool enabled) noexcept
{
	std::lock_guard<std::mutex> lock(mutex_);
	includeBuiltin_ = enabled;
}

bool ShaderLibrary::includeBuiltinEmbedded() const noexcept
{
	std::lock_guard<std::mutex> lock(mutex_);
	return includeBuiltin_;
}

void ShaderLibrary::clearCache() noexcept
{
	std::lock_guard<std::mutex> lock(mutex_);
	fileCache_.clear();
}

void ShaderLibrary::invalidate(std::string_view name) noexcept
{
	std::lock_guard<std::mutex> lock(mutex_);
	const auto it = fileCache_.find(std::string(name));
	if (it != fileCache_.end()) {
		fileCache_.erase(it);
	}
}

std::optional<ShaderBinary> ShaderLibrary::findInFileSystems(
	std::string_view name, std::optional<Kld::ShaderStage> expectedStage) const
{
	const std::string key(name);
	if (const auto cached = fileCache_.find(key); cached != fileCache_.end()) {
		if (matchesStage(cached->second.stage(), expectedStage)) {
			return cached->second;
		}
		return std::nullopt;
	}

	for (const FileSystemMount& mount : fileSystems_) {
		if (mount.io == nullptr) {
			continue;
		}
		std::vector<std::string> candidates;
		candidates.reserve(4u);
		candidates.push_back(key);
		if (!mount.prefix.empty()) {
			candidates.push_back(joinPath(mount.prefix, name));
		}
		if (!mount.extension.empty()
			&& (name.size() < mount.extension.size()
				|| name.substr(name.size() - mount.extension.size()) != mount.extension)) {
			candidates.push_back(key + mount.extension);
			if (!mount.prefix.empty()) {
				candidates.push_back(joinPath(mount.prefix, key + mount.extension));
			}
		}

		for (const std::string& candidate : candidates) {
			if (!mount.io->exists(candidate.c_str())) {
				continue;
			}
			std::vector<std::uint32_t> words = loadSpirvWords(*mount.io, candidate);
			std::optional<Kld::ShaderStage> stage = detectSpirvStage(words);
			if (!stage) {
				if (expectedStage.has_value()) {
					stage = expectedStage;
				} else {
					throw std::runtime_error(
						"ShaderLibrary: could not detect shader stage for '" + candidate + "'");
				}
			}
			ShaderBinary binary(*stage, std::move(words));
			fileCache_.emplace(key, binary);
			if (matchesStage(binary.stage(), expectedStage)) {
				return binary;
			}
			return std::nullopt;
		}
	}
	return std::nullopt;
}

std::optional<ShaderBinary> ShaderLibrary::find(
	std::string_view name, std::optional<Kld::ShaderStage> expectedStage) const
{
	if (name.empty()) {
		return std::nullopt;
	}
	std::lock_guard<std::mutex> lock(mutex_);

	// 1. Explicitly registered in-memory shaders.
	if (const auto it = memoryShaders_.find(std::string(name)); it != memoryShaders_.end()) {
		if (matchesStage(it->second.stage(), expectedStage)) {
			return it->second;
		}
		return std::nullopt;
	}

	// 2. Game-embedded tables (newest registration wins).
	for (auto it = embeddedTables_.rbegin(); it != embeddedTables_.rend(); ++it) {
		if (const EmbeddedShader* found = findInSpan(*it, name)) {
			if (matchesStage(found->stage, expectedStage)) {
				return ShaderBinary(found->stage, found->wordSpan());
			}
			return std::nullopt;
		}
	}

	// 3. Mounted Elv::Io::System VFS search roots.
	if (std::optional<ShaderBinary> fromFs = findInFileSystems(name, expectedStage)) {
		return fromFs;
	}

	// 4. Lotte built-in embedded table.
	if (includeBuiltin_) {
		if (const EmbeddedShader* found = findEmbeddedShader(name)) {
			if (matchesStage(found->stage, expectedStage)) {
				return ShaderBinary(found->stage, found->wordSpan());
			}
			return std::nullopt;
		}
	}

	return std::nullopt;
}

bool ShaderLibrary::has(std::string_view name) const
{
	return find(name).has_value();
}

ShaderBinary ShaderLibrary::require(
	std::string_view name, std::optional<Kld::ShaderStage> expectedStage) const
{
	if (std::optional<ShaderBinary> exact = find(name, expectedStage)) {
		return std::move(*exact);
	}
	if (expectedStage.has_value()) {
		if (std::optional<ShaderBinary> anyStage = find(name, std::nullopt)) {
			throw std::runtime_error(
				"ShaderLibrary: shader '" + std::string(name) + "' has stage '"
				+ shaderStageName(anyStage->stage()) + "', expected '"
				+ shaderStageName(*expectedStage) + "'");
		}
	}
	throw std::out_of_range("ShaderLibrary: shader '" + std::string(name) + "' not found");
}

Pipeline ShaderLibrary::buildGraphicsPipeline(
	const Material::CustomShaderSpec& spec,
	std::vector<Kld::AttributeDescriptor> attributes,
	std::size_t stride,
	std::size_t instanceStride,
	std::string_view fallbackVertex,
	std::string_view fallbackFragment) const
{
	std::vector<ShaderBinary> stages;
	const std::string_view vsName = spec.vertex.empty() ? fallbackVertex : spec.vertex;
	const std::string_view fsName = spec.fragment.empty() ? fallbackFragment : spec.fragment;

	if (!vsName.empty()) {
		stages.push_back(require(vsName, Kld::ShaderStage::Vertex));
	}
	if (!spec.tessControl.empty()) {
		stages.push_back(require(spec.tessControl, Kld::ShaderStage::TessControl));
	}
	if (!spec.tessEval.empty()) {
		stages.push_back(require(spec.tessEval, Kld::ShaderStage::TessEvaluation));
	}
	if (!spec.geometry.empty()) {
		stages.push_back(require(spec.geometry, Kld::ShaderStage::Geometry));
	}
	if (!fsName.empty()) {
		stages.push_back(require(fsName, Kld::ShaderStage::Fragment));
	}

	return Pipeline(std::move(stages), std::move(attributes), stride, instanceStride);
}

ShaderBinary ShaderLibrary::resolveComputeShader(
	const Material::CustomShaderSpec& spec, std::string_view fallbackCompute) const
{
	const std::string_view csName = spec.compute.empty() ? fallbackCompute : spec.compute;
	if (csName.empty()) {
		throw std::out_of_range("ShaderLibrary: no compute shader name specified");
	}
	return require(csName, Kld::ShaderStage::Compute);
}

} // namespace Gfx
} // namespace Lotte
