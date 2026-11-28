/**
 * @file ShaderCacheTests.cpp
 * @brief Verifies the shader cache: hash, identity, layout, validation and the compile path.
 *
 * The cache is the difference between "compile four stages on every launch" and
 * "compile them once", so the properties that matter are exactly the ones these
 * tests check: a key that depends on everything the compiler reads and on nothing
 * else, a path that two machines agree on, a payload that is refused when it
 * cannot be trusted, and - the point of the whole exercise - a second compile that
 * never enters Naga.
 *
 * The storage is a memory filesystem, so nothing here touches the host disk or
 * needs PhysicsFS.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Lotte/GFX/LteShaderCache.hpp>
#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory_resource>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

/** @brief SPIR-V magic number, byte-order independent when compared as a value. */
constexpr std::uint32_t spirvMagic = 0x07230203u;

/** @brief Minimal WGSL vertex stage; the trailing newline matters to the expansion. */
constexpr std::string_view wgslVertexSource = R"(
struct VsOutput {
    @builtin(position) position: vec4<f32>,
    @location(0) uv: vec2<f32>,
};

@vertex
fn main(@location(0) position: vec3<f32>, @location(1) uv: vec2<f32>) -> VsOutput {
    var output: VsOutput;
    output.position = vec4<f32>(position, 1.0);
    output.uv = uv;
    return output;
}
)";

/** @brief Minimal WGSL fragment stage matching the vertex stage's locations. */
constexpr std::string_view wgslFragmentSource = R"(
@fragment
fn main(@location(0) uv: vec2<f32>) -> @location(0) vec4<f32> {
    return vec4<f32>(uv, 0.0, 1.0);
}
)";

/** @brief Turns a string into the byte span the hasher takes. */
std::span<const std::byte> asBytes(std::string_view text)
{
	return std::as_bytes(std::span<const char>(text.data(), text.size()));
}

/** @brief Turns a word list into the byte span the cache takes. */
std::span<const std::byte> asBytes(const std::vector<std::uint32_t>& words)
{
	return std::as_bytes(std::span<const std::uint32_t>(words.data(), words.size()));
}

/** @brief Builds a syntactically valid SPIR-V prefix: magic, version, zeros. */
std::vector<std::uint32_t> makeSpirvPayload(std::uint32_t salt)
{
	return { spirvMagic, 0x00010000u, salt, 0u, salt * 3u + 1u };
}

/** @brief Device over one buffer of a @ref MemoryFilesystem, read and write. */
class MemoryFileDevice final : public Elv::Io::Device {
public:
	/**
	 * @brief Creates a device over @p data.
	 * @param data Buffer the device reads and writes, or null for an invalid device.
	 * @param mode Mode the caller asked for.
	 */
	MemoryFileDevice(std::vector<std::byte>* data, Elv::Io::Mode mode)
		: data_(data)
		, mode_(mode)
	{
		if (data_ == nullptr) {
			return;
		}
		if (mode_ == Elv::Io::Mode::WRITE) {
			data_->clear();
		}
		if (mode_ == Elv::Io::Mode::APPEND) {
			position_ = data_->size();
		}
	}

	size_t read(void* buffer, size_t size, size_t count) override
	{
		if (data_ == nullptr || size == 0 || count == 0 || position_ >= data_->size()) {
			return 0;
		}
		const size_t available = data_->size() - position_;
		const size_t bytes = std::min(size * count, available);
		std::memcpy(buffer, data_->data() + position_, bytes);
		position_ += bytes;
		return bytes / size;
	}

	size_t write(const void* buffer, size_t size, size_t count) override
	{
		if (data_ == nullptr || size == 0 || count == 0) {
			return 0;
		}
		const size_t bytes = size * count;
		if (position_ + bytes > data_->size()) {
			data_->resize(position_ + bytes);
		}
		std::memcpy(data_->data() + position_, buffer, bytes);
		position_ += bytes;
		return count;
	}

	int seek(long offset, Elv::Io::SeekOrigin whence) override
	{
		const long limit = data_ == nullptr ? 0 : static_cast<long>(data_->size());
		long target = offset;
		if (whence == Elv::Io::SeekOrigin::CUR) {
			target = static_cast<long>(position_) + offset;
		} else if (whence == Elv::Io::SeekOrigin::END) {
			target = limit + offset;
		}
		if (target < 0 || target > limit) {
			return 1;
		}
		position_ = static_cast<size_t>(target);
		return 0;
	}

	long tell() override { return static_cast<long>(position_); }
	size_t size() override { return data_ == nullptr ? 0 : data_->size(); }
	bool eof() override { return data_ == nullptr || position_ >= data_->size(); }
	Elv::Io::Mode getMode() const override { return mode_; }
	bool flush() override { return data_ != nullptr; }
	bool isValid() const override { return data_ != nullptr; }

private:
	std::vector<std::byte>* data_;
	Elv::Io::Mode mode_;
	size_t position_ = 0;
};

} // namespace

namespace {

/** @brief Normalizes a path the way the cache writes it: no trailing separator. */
std::string normalizePath(std::string_view path)
{
	while (path.size() > 1 && (path.back() == '/' || path.back() == '\\')) {
		path.remove_suffix(1);
	}
	return std::string(path);
}

/**
 * @brief In-memory @ref Elv::Io::System with the subset of behaviour the cache uses.
 *
 * It models the two properties the production systems have that the cache depends
 * on: a read of a missing file yields an *invalid* device rather than an exception,
 * and `mkdir` creates the whole path.
 */
class MemoryFilesystem final : public Elv::Io::System {
public:
	Elv::Io::Device* open(const char* path, Elv::Io::Mode mode) override
	{
		const std::string key = normalizePath(path);
		auto found = files_.find(key);
		if (mode == Elv::Io::Mode::READ) {
			return new MemoryFileDevice(found == files_.end() ? nullptr : &found->second, mode);
		}
		return new MemoryFileDevice(&files_[key], mode);
	}

	Elv::Io::uDevice openUnique(const char* path, Elv::Io::Mode mode,
								std::pmr::memory_resource* memRes) override
	{
		const std::string key = normalizePath(path);
		auto found = files_.find(key);
		if (mode == Elv::Io::Mode::READ) {
			return Elv::Util::pmr_make_unique<MemoryFileDevice>(
				memRes, found == files_.end() ? nullptr : &found->second, mode);
		}
		return Elv::Util::pmr_make_unique<MemoryFileDevice>(memRes, &files_[key], mode);
	}

	Elv::Io::sDevice openShared(const char* path, Elv::Io::Mode mode,
								std::pmr::memory_resource* memRes) override
	{
		const std::string key = normalizePath(path);
		auto found = files_.find(key);
		if (mode == Elv::Io::Mode::READ) {
			return Elv::Util::pmr_make_shared<MemoryFileDevice>(
				memRes, found == files_.end() ? nullptr : &found->second, mode);
		}
		return Elv::Util::pmr_make_shared<MemoryFileDevice>(memRes, &files_[key], mode);
	}

	bool exists(const char* path) override
	{
		const std::string key = normalizePath(path);
		return files_.count(key) != 0 || directories_.count(key) != 0;
	}

	char separator() const override { return '/'; }

	void enumerate(const char* path, bool withPath, FilenameCallback functor) override
	{
		const std::string prefix = normalizePath(path) + "/";
		for (const auto& entry : files_) {
			if (entry.first.rfind(prefix, 0) == 0
					&& entry.first.find('/', prefix.size()) == std::string::npos) {
				functor(withPath ? entry.first.c_str() : entry.first.c_str() + prefix.size());
			}
		}
	}

	void enumerate(const char* path, FilesystemCallback functor) override
	{
		enumerate(path, true, [this, &functor](const char* full) {
			const std::string name = std::string(full).substr(std::string(full).find_last_of('/') + 1);
			functor(this, full, name.c_str());
		});
	}

	bool isDirectory(const char* path) override
	{
		return directories_.count(normalizePath(path)) != 0;
	}
	bool isSymlink(const char*) override { return false; }
	bool isFile(const char* path) override { return files_.count(normalizePath(path)) != 0; }

	bool mkdir(const char* dir) override
	{
		const std::string key = normalizePath(dir);
		std::string current;
		for (const char character : key) {
			current.push_back(character);
			if (character == '/' && current.size() > 1) {
				directories_.insert(current.substr(0, current.size() - 1));
			}
		}
		directories_.insert(key);
		return true;
	}

	bool remove(const char* path) override
	{
		const std::string key = normalizePath(path);
		const bool removedFile = files_.erase(key) != 0;
		const bool removedDirectory = directories_.erase(key) != 0;
		return removedFile || removedDirectory;
	}

	// ---- helpers the tests use, not part of the Elv::Io::System contract ----

	/**
	 * @brief Replaces a file's content directly, bypassing the cache.
	 *
	 * The parent directories are created as a store would, because the cache
	 * requires the target directory to exist before it probes for an entry.
	 *
	 * @param path Path to write.
	 * @param bytes Content to store.
	 */
	void putFile(const std::string& path, std::span<const std::byte> bytes)
	{
		const std::string key = normalizePath(path);
		const std::size_t separator = key.find_last_of('/');
		if (separator != std::string::npos && separator != 0) {
			mkdir(key.substr(0, separator).c_str());
		}
		std::vector<std::byte>& target = files_[key];
		target.assign(bytes.begin(), bytes.end());
	}

	/**
	 * @brief Lists the files directly inside a directory.
	 * @param directory Directory to list.
	 * @return Relative names, sorted.
	 */
	std::vector<std::string> namesIn(std::string_view directory) const
	{
		std::vector<std::string> names;
		const std::string prefix = normalizePath(directory) + "/";
		for (const auto& entry : files_) {
			if (entry.first.rfind(prefix, 0) == 0
					&& entry.first.find('/', prefix.size()) == std::string::npos) {
				names.push_back(entry.first.substr(prefix.size()));
			}
		}
		std::sort(names.begin(), names.end());
		return names;
	}

	/** @brief Number of files in the whole tree. */
	std::size_t fileCount() const { return files_.size(); }

private:
	std::map<std::string, std::vector<std::byte>> files_;
	std::set<std::string> directories_ { "/" };
};

/** @brief A cache over @p filesystem with the default directory. */
Lotte::Gfx::ShaderCache makeCache(MemoryFilesystem& filesystem,
								  std::string_view directory = "/shadercache")
{
	Lotte::Gfx::ShaderCacheSettings settings;
	settings.iosys = &filesystem;
	settings.directory = std::string(directory);
	return Lotte::Gfx::ShaderCache(settings);
}

} // namespace


TEST_CASE("FNV-1a 128 matches the published reference vectors", "[shadercache][hash]")
{
	using Elv::Util::Hash128;

	const auto hashOf = [](std::string_view text) {
		return Elv::Util::fnv1a128(asBytes(text));
	};

	// The FNV reference page lists these three; they are the whole reason the
	// 128-bit variant is trusted over a hand-rolled mix.
	CHECK(hashOf("") == (Hash128 { 0x6c62272e07bb0142ull, 0x62b821756295c58dull }));
	CHECK(hashOf("a") == (Hash128 { 0xd228cb696f1a8cafull, 0x78912b704e4a8964ull }));
	CHECK(hashOf("foobar") == (Hash128 { 0x343e1662793c64bfull, 0x6f0d3597ba446f18ull }));

	// Streaming has to agree with the one-shot call, because a cache key is built
	// from several `update()` calls.
	Elv::Util::Fnv1a128 incremental;
	incremental.update(asBytes("foo"));
	incremental.update(asBytes("bar"));
	CHECK(incremental.finalize() == hashOf("foobar"));

	// reset() must return to the offset basis, not to zero.
	incremental.reset();
	CHECK(incremental.finalize() == hashOf(""));

	CHECK(Hash128 {}.isZero());
	CHECK_FALSE(hashOf("a").isZero());
	CHECK(hashOf("") < hashOf("a"));
}

TEST_CASE("A shader id depends on the source, the options and the compiler", "[shadercache][identity]")
{
	using namespace Lotte::Gfx;

	const std::string tag = shaderToolchainTag();
	REQUIRE_FALSE(tag.empty());

	ShaderCacheKey key;
	key.language = ShaderSourceLanguage::Wgsl;
	key.stage = Kld::ShaderStage::Vertex;
	key.entryPoint = "main";
	key.source = wgslVertexSource;

	const ShaderId base = computeShaderId(key, tag);
	CHECK_FALSE(base.empty());
	CHECK(computeShaderId(key, tag) == base);

	SECTION("every field that changes the module changes the id") {
		ShaderCacheKey edited = key;
		edited.stage = Kld::ShaderStage::Fragment;
		CHECK(computeShaderId(edited, tag) != base);

		edited = key;
		edited.language = ShaderSourceLanguage::Glsl;
		CHECK(computeShaderId(edited, tag) != base);

		edited = key;
		edited.entryPoint = "vertexMain";
		CHECK(computeShaderId(edited, tag) != base);

		edited = key;
		edited.source = wgslFragmentSource;
		CHECK(computeShaderId(edited, tag) != base);

		edited = key;
		edited.generateDebugInfo = true;
		CHECK(computeShaderId(edited, tag) != base);

		CHECK(computeShaderId(key, tag + " (patched)") != base);
	}

	SECTION("the debug name only matters when debug info is emitted") {
		ShaderCacheKey renamed = key;
		renamed.debugName = "renamed.vert.wgsl";
		CHECK(computeShaderId(renamed, tag) == base);

		ShaderCacheKey debugA = key;
		debugA.generateDebugInfo = true;
		debugA.debugName = "a.vert.wgsl";
		ShaderCacheKey debugB = debugA;
		debugB.debugName = "b.vert.wgsl";
		CHECK(computeShaderId(debugA, tag) != computeShaderId(debugB, tag));
	}

	SECTION("fields cannot be ambiguous by concatenation") {
		ShaderCacheKey left = key;
		left.entryPoint = "ab";
		left.source = "c";
		ShaderCacheKey right = key;
		right.entryPoint = "a";
		right.source = "bc";
		CHECK(computeShaderId(left, tag) != computeShaderId(right, tag));
	}
}

TEST_CASE("A shader id round-trips through its UUID text form", "[shadercache][identity]")
{
	using namespace Lotte::Gfx;

	ShaderCacheKey key;
	key.stage = Kld::ShaderStage::Compute;
	key.source = wgslVertexSource;
	const ShaderId id = computeShaderId(key, shaderToolchainTag());
	const std::string text = id.toString();

	REQUIRE(text.size() == 36);
	CHECK(text[8] == '-');
	CHECK(text[13] == '-');
	CHECK(text[18] == '-');
	CHECK(text[23] == '-');
	CHECK(text.find_first_not_of("0123456789abcdef-") == std::string::npos);

	CHECK(ShaderId::fromString(text) == std::optional<ShaderId>(id));

	// The bare 32-digit form and an upper-case spelling are the same identity: an
	// id is copied between machines by hand often enough to matter.
	std::string bare;
	for (const char character : text) {
		if (character != '-') {
			bare.push_back(character);
		}
	}
	CHECK(ShaderId::fromString(bare) == std::optional<ShaderId>(id));
	std::string upper = text;
	std::transform(upper.begin(), upper.end(), upper.begin(),
				   [](char character) { return static_cast<char>(std::toupper(character)); });
	CHECK(ShaderId::fromString(upper) == std::optional<ShaderId>(id));

	CHECK_FALSE(ShaderId::fromString("").has_value());
	CHECK_FALSE(ShaderId::fromString("not-a-hash").has_value());
	CHECK_FALSE(ShaderId::fromString("0123456789abcdef").has_value()); // too short
	CHECK_FALSE(ShaderId::fromString(bare + "0").has_value());          // too long
}


TEST_CASE("The cache stores artefacts under root/target/id.extension", "[shadercache][storage]")
{
	using namespace Lotte::Gfx;

	MemoryFilesystem filesystem;
	ShaderCache cache = makeCache(filesystem);

	ShaderCacheKey key;
	key.source = wgslVertexSource;
	const ShaderId id = computeShaderId(key, shaderToolchainTag());
	const std::vector<std::uint32_t> words = makeSpirvPayload(7);

	CHECK(cache.directoryFor(ShaderCacheTarget::Vulkan) == "/shadercache/vulkan");
	CHECK(cache.pathFor(id, ShaderCacheTarget::Vulkan, ShaderArtifactKind::SpirV)
		  == "/shadercache/vulkan/" + id.toString() + ".spv");
	CHECK(cache.pathFor(id, ShaderCacheTarget::Gles, ShaderArtifactKind::GlslEs)
		  == "/shadercache/gles/" + id.toString() + ".glsl");

	// The vocabularies *are* the layout: changing a name moves every file.
	CHECK(std::string(shaderCacheTargetName(ShaderCacheTarget::Vulkan)) == "vulkan");
	CHECK(std::string(shaderCacheTargetName(ShaderCacheTarget::D3D12)) == "d3d12");
	CHECK(std::string(shaderArtifactKindName(ShaderArtifactKind::Dxil)) == "dxil");
	CHECK(std::string(shaderArtifactKindExtension(ShaderArtifactKind::SpirV)) == "spv");
	CHECK(std::string(shaderArtifactKindExtension(ShaderArtifactKind::Dxil)) == "dxil");
	CHECK(shaderArtifactIsText(ShaderArtifactKind::Hlsl));
	CHECK_FALSE(shaderArtifactIsText(ShaderArtifactKind::SpirV));
	CHECK_FALSE(shaderArtifactIsText(ShaderArtifactKind::ProgramBinary));

	SECTION("a miss, a store and a hit") {
		std::vector<std::byte> readBack;
		CHECK_FALSE(cache.load(id, ShaderCacheTarget::Vulkan, ShaderArtifactKind::SpirV, readBack));
		CHECK(cache.stats().misses == 1);
		CHECK(cache.stats().lookups() == 1);

		REQUIRE(cache.store(id, ShaderCacheTarget::Vulkan, ShaderArtifactKind::SpirV, asBytes(words)));
		CHECK(cache.stats().stores == 1);
		CHECK(cache.stats().bytesWritten == words.size() * sizeof(std::uint32_t));
		CHECK(filesystem.isDirectory("/shadercache/vulkan"));
		const std::vector<std::string> names = filesystem.namesIn("/shadercache/vulkan");
		REQUIRE(names.size() == 1);
		CHECK(names.front() == id.toString() + ".spv");

		REQUIRE(cache.load(id, ShaderCacheTarget::Vulkan, ShaderArtifactKind::SpirV, readBack));
		CHECK(cache.stats().hits == 1);
		CHECK(cache.stats().bytesRead == words.size() * sizeof(std::uint32_t));
		REQUIRE(readBack.size() == words.size() * sizeof(std::uint32_t));
		std::vector<std::uint32_t> decoded(readBack.size() / sizeof(std::uint32_t));
		std::memcpy(decoded.data(), readBack.data(), readBack.size());
		CHECK(decoded == words);
	}

	SECTION("the artefact of one target does not shadow another") {
		std::vector<std::byte> readBack;
		REQUIRE(cache.store(id, ShaderCacheTarget::Vulkan, ShaderArtifactKind::SpirV, asBytes(words)));
		REQUIRE(cache.store(id, ShaderCacheTarget::Gl, ShaderArtifactKind::Glsl, asBytes("#version 450\n")));
		CHECK(filesystem.fileCount() == 2);

		REQUIRE(cache.remove(id, ShaderCacheTarget::Vulkan, ShaderArtifactKind::SpirV));
		CHECK(filesystem.fileCount() == 1);
		CHECK_FALSE(cache.remove(id, ShaderCacheTarget::Vulkan, ShaderArtifactKind::SpirV));
		// The GL artefact is untouched and still served.
		REQUIRE(cache.load(id, ShaderCacheTarget::Gl, ShaderArtifactKind::Glsl, readBack));
		CHECK(std::string(readBack.begin(), readBack.end()) == "#version 450\n");
	}

	SECTION("a trailing separator in the root does not double up") {
		MemoryFilesystem other;
		ShaderCache separatorRoot = makeCache(other, "/shadercache/");
		CHECK(separatorRoot.directoryFor(ShaderCacheTarget::Vulkan) == "/shadercache/vulkan");
		CHECK(separatorRoot.settings().directory == "/shadercache");
	}
}


TEST_CASE("A cached artefact is validated before it is trusted", "[shadercache][validation]")
{
	using namespace Lotte::Gfx;

	const std::vector<std::uint32_t> good = makeSpirvPayload(1);
	const std::span<const std::byte> goodBytes = asBytes(good);
	CHECK_FALSE(shaderArtifactIsValid(ShaderArtifactKind::SpirV, {}));
	CHECK(shaderArtifactIsValid(ShaderArtifactKind::SpirV, goodBytes));
	// One byte short is not a word-aligned module.
	CHECK_FALSE(shaderArtifactIsValid(ShaderArtifactKind::SpirV, goodBytes.first(goodBytes.size() - 1)));
	// A foreign magic number is not SPIR-V, however well aligned it is.
	std::vector<std::uint32_t> foreign = good;
	foreign.front() = 0xDEADBEEFu;
	CHECK_FALSE(shaderArtifactIsValid(ShaderArtifactKind::SpirV, asBytes(foreign)));
	// Text has no header: non-empty is the whole contract.
	CHECK(shaderArtifactIsValid(ShaderArtifactKind::Glsl, asBytes("#version 450\n")));
	CHECK_FALSE(shaderArtifactIsValid(ShaderArtifactKind::Glsl, {}));

	SECTION("a corrupt entry is rejected and healed by the next store") {
		MemoryFilesystem filesystem;
		ShaderCache cache = makeCache(filesystem);
		ShaderCacheKey key;
		key.source = wgslVertexSource;
		const ShaderId id = computeShaderId(key, shaderToolchainTag());

		// Something wrote a file that is not a module: the cache must not hand it to
		// a driver, which is the failure this validation exists to prevent.
		const std::vector<std::uint32_t> garbage = { 0u, 1u, 2u, 3u };
		filesystem.putFile(cache.pathFor(id, ShaderCacheTarget::Vulkan, ShaderArtifactKind::SpirV),
						   asBytes(garbage));

		std::vector<std::byte> payload;
		CHECK_FALSE(cache.load(id, ShaderCacheTarget::Vulkan, ShaderArtifactKind::SpirV, payload));
		CHECK(cache.stats().rejected == 1);
		CHECK(cache.stats().hits == 0);
		CHECK(payload.empty());

		REQUIRE(cache.store(id, ShaderCacheTarget::Vulkan, ShaderArtifactKind::SpirV, goodBytes));
		CHECK(cache.load(id, ShaderCacheTarget::Vulkan, ShaderArtifactKind::SpirV, payload));
		CHECK(cache.stats().hits == 1);
	}
}

TEST_CASE("The cache can be disabled in either direction", "[shadercache][policy]")
{
	using namespace Lotte::Gfx;

	MemoryFilesystem filesystem;
	ShaderCacheKey key;
	key.source = wgslVertexSource;
	const ShaderId id = computeShaderId(key, shaderToolchainTag());
	const std::vector<std::uint32_t> words = makeSpirvPayload(3);
	std::vector<std::byte> payload;

	SECTION("no I/O system means no cache at all") {
		ShaderCache cache((ShaderCacheSettings {}));
		CHECK_FALSE(cache.enabled());
		CHECK_FALSE(cache.readEnabled());
		CHECK_FALSE(cache.writeEnabled());
		CHECK_FALSE(cache.store(id, ShaderCacheTarget::Vulkan, ShaderArtifactKind::SpirV, asBytes(words)));
		CHECK_FALSE(cache.load(id, ShaderCacheTarget::Vulkan, ShaderArtifactKind::SpirV, payload));
		CHECK(cache.stats().stores == 0);
		CHECK(cache.stats().storeFailures == 0);
	}

	SECTION("write-disabled compiles but never stores") {
		ShaderCacheSettings settings;
		settings.iosys = &filesystem;
		settings.writeEnabled = false;
		ShaderCache cache(settings);
		CHECK(cache.enabled());
		CHECK_FALSE(cache.writeEnabled());
		CHECK_FALSE(cache.store(id, ShaderCacheTarget::Vulkan, ShaderArtifactKind::SpirV, asBytes(words)));
		CHECK(cache.stats().storeFailures == 0);
		CHECK(filesystem.fileCount() == 0);
	}

	SECTION("read-disabled ignores what is on disk") {
		ShaderCacheSettings settings;
		settings.iosys = &filesystem;
		settings.readEnabled = false;
		ShaderCache cache(settings);
		REQUIRE(cache.store(id, ShaderCacheTarget::Vulkan, ShaderArtifactKind::SpirV, asBytes(words)));
		CHECK_FALSE(cache.load(id, ShaderCacheTarget::Vulkan, ShaderArtifactKind::SpirV, payload));
		CHECK(cache.stats().hits == 0);
		CHECK(cache.stats().misses == 1);
	}

	SECTION("an empty id is never stored or served") {
		ShaderCache cache = makeCache(filesystem);
		CHECK_FALSE(cache.store(ShaderId {}, ShaderCacheTarget::Vulkan, ShaderArtifactKind::SpirV,
								asBytes(words)));
		CHECK_FALSE(cache.load(ShaderId {}, ShaderCacheTarget::Vulkan, ShaderArtifactKind::SpirV, payload));
		CHECK(filesystem.fileCount() == 0);
	}
}



TEST_CASE("A warm shader cache keeps the compiler out of the path", "[shadercache][shader]")
{
	using namespace Lotte::Gfx;

	MemoryFilesystem filesystem;
	ShaderCache cache = makeCache(filesystem);
	const std::vector<ShaderStageSource> stages = {
		{ Kld::ShaderStage::Vertex, wgslVertexSource, "ui.vert.wgsl" },
		{ Kld::ShaderStage::Fragment, wgslFragmentSource, "ui.frag.wgsl" },
	};

	const std::vector<ShaderBinary> first = compileShaderProgram(nullptr, stages, {}, &cache);
	REQUIRE(first.size() == 2);
	CHECK(first[0].words().front() == spirvMagic);
	CHECK(cache.stats().hits == 0);
	CHECK(cache.stats().misses == 2);
	CHECK(cache.stats().stores == 2);
	CHECK(cache.stats().compileNanos > 0);
	// Both stages landed in the target directory, one file each.
	CHECK(filesystem.namesIn("/shadercache/vulkan").size() == 2);

	cache.resetStats();
	const std::vector<ShaderBinary> warm = compileShaderProgram(nullptr, stages, {}, &cache);
	REQUIRE(warm.size() == first.size());
	CHECK(cache.stats().hits == 2);
	CHECK(cache.stats().misses == 0);
	CHECK(cache.stats().stores == 0);
	// The point of the whole cache: a warm run never enters the compiler.
	CHECK(cache.stats().compileNanos == 0);
	for (std::size_t index = 0; index < warm.size(); ++index) {
		CHECK(warm[index].stage() == first[index].stage());
		CHECK(warm[index].words() == first[index].words());
	}

	SECTION("a deleted artefact recompiles only its own stage") {
		const std::vector<std::string> names = filesystem.namesIn("/shadercache/vulkan");
		REQUIRE(names.size() == 2);
		REQUIRE(filesystem.remove(("/shadercache/vulkan/" + names.front()).c_str()));

		cache.resetStats();
		const std::vector<ShaderBinary> third = compileShaderProgram(nullptr, stages, {}, &cache);
		CHECK(cache.stats().hits == 1);
		CHECK(cache.stats().misses == 1);
		CHECK(cache.stats().stores == 1);
		REQUIRE(third.size() == warm.size());
		// The recompiled bytes are identical to the ones served from the cache.
		for (std::size_t index = 0; index < third.size(); ++index) {
			CHECK(third[index].words() == warm[index].words());
		}
	}

	SECTION("an edited source is a different shader") {
		const std::string editedSource = std::string(wgslFragmentSource) + "\n// tuned\n";
		const std::vector<ShaderStageSource> edited = {
			{ Kld::ShaderStage::Vertex, wgslVertexSource, "ui.vert.wgsl" },
			{ Kld::ShaderStage::Fragment, editedSource, "ui.frag.wgsl" },
		};
		cache.resetStats();
		const std::vector<ShaderBinary> binaries = compileShaderProgram(nullptr, edited, {}, &cache);
		REQUIRE(binaries.size() == 2);
		CHECK(cache.stats().hits == 1);
		CHECK(cache.stats().misses == 1);
		CHECK(cache.stats().stores == 1);
		CHECK(filesystem.namesIn("/shadercache/vulkan").size() == 3);
	}
}
