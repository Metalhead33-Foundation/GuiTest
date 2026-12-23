#ifndef ELVPACKAGELINKER_HPP
#define ELVPACKAGELINKER_HPP
/**
 * @file ElvPackageLinker.hpp
 * @brief Package dependency resolver and archive-field linker on top of manifests.
 */
#include <Elvavena/Io/ElvPackageManifest.hpp>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Elv {
namespace Io {

/** @brief Registers manifests and computes dependency-first load orders. */
class MH_UTIL_API PackageResolver {
public:
	/// @brief Adds @p manifest; false for an empty/duplicate name.
	bool addPackage(PackageManifest manifest);
	/// @brief Number of registered packages.
	[[nodiscard]] std::size_t size() const noexcept { return packages_.size(); }
	/// @brief Package named @p name, or null.
	[[nodiscard]] const PackageManifest* find(std::string_view name) const noexcept;
	/// @brief Resolves @p root's dependencies first; false with @p error on missing/cycle/version.
bool resolve(std::string_view root, std::vector<std::string>& order, std::string& error) const;
/// @brief Resolves every package in name order; dependencies always precede dependents.
bool resolveAll(std::vector<std::string>& order, std::string& error) const;
private:
bool visit(const std::string& name, std::vector<std::string>& order,
std::vector<std::string>& visiting, std::vector<std::string>& done,
std::string& error) const;
std::vector<PackageManifest> packages_;
};

/** @brief Field lookup over one opened package archive (name, version and typed fields). */
class MH_UTIL_API PackageLinker {
public:
/// @brief Wraps an opened reader; throws nothing, reads on demand.
explicit PackageLinker(const VersionedArchiveReader& reader) noexcept;
/// @brief Package name from the archive header.
[[nodiscard]] const std::string& packageName() const noexcept;
/// @brief Package version from the archive header.
[[nodiscard]] std::uint16_t packageVersion() const noexcept;
/// @brief True when the archive holds `(name, tag)`.
[[nodiscard]] bool hasField(std::string_view name, std::uint32_t tag) const noexcept;
/// @brief Value of `(name, tag)`, or null.
[[nodiscard]] std::optional<ArchiveValue> field(std::string_view name, std::uint32_t tag) const;
/// @brief Distinct field names in archive order.
[[nodiscard]] std::vector<std::string> fieldNames() const;
/// @brief Manifest stored in the archive, or null when absent/malformed.
[[nodiscard]] std::optional<PackageManifest> manifest() const;
private:
const VersionedArchiveReader* reader_ = nullptr;
};

} // namespace Io
} // namespace Elv
#endif // ELVPACKAGELINKER_HPP
