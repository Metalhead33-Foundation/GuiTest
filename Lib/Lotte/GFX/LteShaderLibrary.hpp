#ifndef LTESHADERLIBRARY_HPP
#define LTESHADERLIBRARY_HPP
/**
 * @file LteShaderLibrary.hpp
 * @brief Unified precompiled SPIR-V shader loader and lookup registry.
 *
 * Lotte ships built-in shaders compiled offline into `libLotte.so`
 * (@ref Lotte::Gfx::embeddedShader). Games and mods frequently also supply their own
 * precompiled Vulkan 1.0 SPIR-V shaders — either packed into a virtual filesystem
 * accessed through `Elv::Io::System` (for example `PhysFS::System` or an `.epak` archive),
 * embedded directly into the game executable via `ShaderGen`, or registered in memory.
 *
 * @section lte_shader_library_order Lookup priority
 *
 * `ShaderLibrary::find` searches registered sources in strict override order:
 * 1. Explicitly registered in-memory `ShaderBinary` objects.
 * 2. Registered game-embedded `EmbeddedShader` tables (in reverse registration order,
 *    so a later override beats an earlier table).
 * 3. Mounted `Elv::Io::System` virtual filesystem search roots (cached on load).
 * 4. Lotte's built-in `embeddedShaders()` table (enabled by default).
 *
 * @note No shader compiler is ever linked or invoked at run time
 *       ([`docs/graphics/OFFLINE_SHADERS.md`](../../../docs/graphics/OFFLINE_SHADERS.md)).
 *       Every module loaded here must already be valid Vulkan 1.0 SPIR-V with entry point
 *       `"main"`.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <Elvavena/Io/ElvIoSystem.hpp>
#include <Kaldi/KaldiOperation.hpp>
#include <Kaldi/KldVertexFormat.hpp>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Lotte {
namespace Gfx {

/**
 * @brief Infers the pipeline stage of a SPIR-V module from its first `OpEntryPoint`.
 *
 * Scans the SPIR-V header (magic `0x07230203`, at least five words) and walks the
 * instruction stream looking for `OpEntryPoint` (opcode `15`). Maps the Vulkan
 * `ExecutionModel` (`Vertex`, `TessellationControl`, `TessellationEvaluation`,
 * `Geometry`, `Fragment`, `GLCompute`) to @ref Kld::ShaderStage.
 *
 * @param words Non-owning view over the little-endian SPIR-V word stream.
 * @return The detected stage, or `std::nullopt` when the module is malformed or uses
 *         an unsupported execution model.
 */
[[nodiscard]] MH_LOTTE_API std::optional<Kld::ShaderStage> detectSpirvStage(
	std::span<const std::uint32_t> words) noexcept;

/**
 * @brief Reads a precompiled SPIR-V module from an `Elv::Io::Device`.
 *
 * Validates that the payload is at least 20 bytes, a multiple of 4 bytes, and begins
 * with either the little-endian (`0x07230203`) or big-endian (`0x03022307`) SPIR-V
 * magic number. Big-endian streams are byte-swapped into native little-endian words via
 * `Elv::Util::convert_endian`.
 *
 * @param device Open readable device positioned at the start of the `.spv` blob.
 * @return The SPIR-V word vector.
 * @throws std::runtime_error When the device cannot be read, the size is invalid, or
 *         the magic number does not match SPIR-V.
 */
[[nodiscard]] MH_LOTTE_API std::vector<std::uint32_t> loadSpirvWords(Elv::Io::Device& device);

/**
 * @brief Reads a precompiled SPIR-V module from an `Elv::Io::System` path.
 * @param io Virtual filesystem (for example `PhysFS::System`).
 * @param path Path to the `.spv` file.
 * @return The SPIR-V word vector.
 * @throws std::runtime_error When the file cannot be opened or is not valid SPIR-V.
 */
[[nodiscard]] MH_LOTTE_API std::vector<std::uint32_t> loadSpirvWords(
	Elv::Io::System& io, std::string_view path);

/**
 * @brief Loads a @ref ShaderBinary with an explicit pipeline stage from a device.
 * @param stage Pipeline stage the module implements.
 * @param device Open readable device containing SPIR-V bytes.
 * @return The owning @ref ShaderBinary.
 */
[[nodiscard]] MH_LOTTE_API ShaderBinary loadShaderBinary(
	Kld::ShaderStage stage, Elv::Io::Device& device);

/**
 * @brief Loads a @ref ShaderBinary with an explicit pipeline stage from a VFS path.
 * @param stage Pipeline stage the module implements.
 * @param io Virtual filesystem (for example `PhysFS::System`).
 * @param path Path to the `.spv` file.
 * @return The owning @ref ShaderBinary.
 */
[[nodiscard]] MH_LOTTE_API ShaderBinary loadShaderBinary(
	Kld::ShaderStage stage, Elv::Io::System& io, std::string_view path);

/**
 * @brief Loads a @ref ShaderBinary from a device, inferring its stage from `OpEntryPoint`.
 * @param device Open readable device containing SPIR-V bytes.
 * @return The owning @ref ShaderBinary.
 * @throws std::runtime_error When the stage cannot be inferred.
 */
[[nodiscard]] MH_LOTTE_API ShaderBinary loadShaderBinary(Elv::Io::Device& device);

/**
 * @brief Loads a @ref ShaderBinary from a VFS path, inferring its stage from `OpEntryPoint`.
 * @param io Virtual filesystem (for example `PhysFS::System`).
 * @param path Path to the `.spv` file.
 * @return The owning @ref ShaderBinary.
 * @throws std::runtime_error When the file cannot be opened or the stage cannot be inferred.
 */
[[nodiscard]] MH_LOTTE_API ShaderBinary loadShaderBinary(
	Elv::Io::System& io, std::string_view path);

/**
 * @brief Thread-safe registry resolving precompiled SPIR-V shaders by name or VFS path.
 *
 * Unifies in-memory overrides, game-embedded `EmbeddedShader` tables generated by
 * `ShaderGen`, mounted `Elv::Io::System` directories (typically `PhysFS::System`), and
 * Lotte's built-in embedded shader table behind one lookup API.
 */
class MH_LOTTE_API ShaderLibrary {
public:
	/** @brief Constructs an empty library with built-in embedded fallback enabled. */
	ShaderLibrary() = default;

	/** @brief Registers or replaces an in-memory shader under @p name. */
	void registerShader(std::string name, ShaderBinary binary);
	/** @brief Registers or replaces an in-memory shader by copying @p words. */
	void registerShader(std::string name, Kld::ShaderStage stage,
						std::span<const std::uint32_t> words);

	/**
	 * @brief Registers a static game-embedded shader table (for example from `ShaderGen`).
	 *
	 * The span must outlive the @ref ShaderLibrary. Later registrations take precedence
	 * over earlier ones when names collide.
	 */
	void registerEmbeddedTable(std::span<const EmbeddedShader> table);

	/**
	 * @brief Adds an `Elv::Io::System` search root for `.spv` shader files.
	 *
	 * For each lookup `name`, tries `name`, `<searchPrefix>/<name>`, and
	 * `<searchPrefix>/<name><defaultExtension>` (plus `<name><defaultExtension>` when
	 * `searchPrefix` is empty). The filesystem must outlive this library.
	 *
	 * @param io Virtual filesystem to read from (e.g. `PhysFS::System`).
	 * @param searchPrefix Optional directory prefix inside @p io (e.g. `"shaders"`).
	 * @param defaultExtension Extension appended when omitted (default `".spv"`).
	 */
	void addFileSystem(Elv::Io::System& io, std::string searchPrefix = "",
					   std::string defaultExtension = ".spv");

	/** @brief Controls whether Lotte's built-in `embeddedShaders()` acts as the final fallback. */
	void setIncludeBuiltinEmbedded(bool enabled) noexcept;
	/** @brief Reports whether Lotte's built-in embedded shaders are enabled as fallback. */
	[[nodiscard]] bool includeBuiltinEmbedded() const noexcept;

	/** @brief Drops all cached shaders loaded from mounted filesystems. */
	void clearCache() noexcept;
	/** @brief Evicts a single cached filesystem shader by @p name. */
	void invalidate(std::string_view name) noexcept;
	/** @brief Returns true when @p name can be resolved from any configured source. */
	[[nodiscard]] bool has(std::string_view name) const;

	/**
	 * @brief Looks up a shader module by name or VFS path.
	 * @param name Logical shader name (e.g. `"portal.frag"`) or VFS path.
	 * @param expectedStage Optional stage assertion; returns `std::nullopt` if mismatched.
	 * @return The resolved owning @ref ShaderBinary, or `std::nullopt` when absent or wrong stage.
	 */
	[[nodiscard]] std::optional<ShaderBinary> find(
		std::string_view name,
		std::optional<Kld::ShaderStage> expectedStage = std::nullopt) const;

	/**
	 * @brief Looks up a shader module by name or VFS path, throwing on failure.
	 * @param name Logical shader name or VFS path.
	 * @param expectedStage Optional stage assertion.
	 * @return The resolved owning @ref ShaderBinary.
	 * @throws std::out_of_range When the shader cannot be found.
	 * @throws std::runtime_error When the resolved shader has an unexpected stage.
	 */
	[[nodiscard]] ShaderBinary require(
		std::string_view name,
		std::optional<Kld::ShaderStage> expectedStage = std::nullopt) const;

	/**
	 * @brief Builds a graphics @ref Pipeline from a material's @ref Material::CustomShaderSpec.
	 *
	 * Uses each non-empty stage in @p spec, falling back to @p fallbackVertex and
	 * @p fallbackFragment when the corresponding stage is omitted.
	 */
	[[nodiscard]] Pipeline buildGraphicsPipeline(
		const Material::CustomShaderSpec& spec,
		std::vector<Kld::AttributeDescriptor> attributes,
		std::size_t stride,
		std::size_t instanceStride = 0,
		std::string_view fallbackVertex = "",
		std::string_view fallbackFragment = "") const;

	/**
	 * @brief Resolves a compute shader from @p spec or @p fallbackCompute.
	 * @throws std::out_of_range When neither specifies a resolvable compute shader.
	 */
	[[nodiscard]] ShaderBinary resolveComputeShader(
		const Material::CustomShaderSpec& spec,
		std::string_view fallbackCompute = "") const;

private:
	struct FileSystemMount {
		Elv::Io::System* io = nullptr;
		std::string prefix;
		std::string extension;
	};

	[[nodiscard]] std::optional<ShaderBinary> findInFileSystems(
		std::string_view name,
		std::optional<Kld::ShaderStage> expectedStage) const;
	[[nodiscard]] static bool matchesStage(
		Kld::ShaderStage actual,
		std::optional<Kld::ShaderStage> expected) noexcept;
	[[nodiscard]] static std::string joinPath(std::string_view prefix, std::string_view name);

	mutable std::mutex mutex_;
	std::unordered_map<std::string, ShaderBinary> memoryShaders_;
	std::vector<std::span<const EmbeddedShader>> embeddedTables_;
	std::vector<FileSystemMount> fileSystems_;
	mutable std::unordered_map<std::string, ShaderBinary> fileCache_;
	bool includeBuiltin_ = true;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTESHADERLIBRARY_HPP
