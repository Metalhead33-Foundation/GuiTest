#include <Elvavena/Io/ElvPackageManifest.hpp>
#include <cstdlib>
#include <limits>

namespace Elv {
namespace Io {

std::string PackageVersion::toString() const
{
	return std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(patch);
}

std::string_view manifestStatusName(ManifestStatus status) noexcept
{
	switch (status) {
	case ManifestStatus::Ok: return "ok";
	case ManifestStatus::InvalidName: return "invalid-name";
	case ManifestStatus::InvalidVersion: return "invalid-version";
	case ManifestStatus::MissingField: return "missing-field";
	case ManifestStatus::DeviceError: return "device";
	case ManifestStatus::BadArchive: return "bad-archive";
	}
	return "bad-archive";
}

std::optional<PackageVersion> parsePackageVersion(std::string_view text)
{
	const auto parsePart = [](std::string_view part, std::uint16_t& out) {
		if (part.empty())
			return false;
		unsigned long value = 0;
		for (const char character : part) {
			if (character < '0' || character > '9')
				return false;
			value = value * 10 + static_cast<unsigned long>(character - '0');
			if (value > 65535ul)
				return false;
		}
		out = static_cast<std::uint16_t>(value);
		return true;
	};
	const std::size_t first = text.find('.');
	if (first == std::string_view::npos)
		return std::nullopt;
	const std::size_t second = text.find('.', first + 1);
	if (second == std::string_view::npos || text.find('.', second + 1) != std::string_view::npos)
		return std::nullopt;
	PackageVersion version;
	if (!parsePart(text.substr(0, first), version.major)
		|| !parsePart(text.substr(first + 1, second - first - 1), version.minor)
		|| !parsePart(text.substr(second + 1), version.patch))
		return std::nullopt;
	return version;
}

bool versionInRange(const PackageVersion& version, const PackageDependency& dependency) noexcept
{
	const auto less = [](const PackageVersion& left, const PackageVersion& right) {
		if (left.major != right.major)
			return left.major < right.major;
		if (left.minor != right.minor)
			return left.minor < right.minor;
		return left.patch < right.patch;
	};
	if (less(version, dependency.minimum))
		return false;
	if (dependency.hasMaximum && less(dependency.maximum, version))
		return false;
	return true;
}

bool writePackageManifest(VersionedArchiveWriter& writer, const PackageManifest& manifest,
		ManifestStatus* status)
{
	const auto fail = [status](ManifestStatus value) {
		if (status != nullptr)
			*status = value;
		return false;
	};
	if (manifest.name.empty())
		return fail(ManifestStatus::InvalidName);
	if (!writer.write("manifest.name", PackageManifestTag, manifest.name)
		|| !writer.write("manifest.major", PackageManifestTag, std::int64_t(manifest.version.major))
		|| !writer.write("manifest.minor", PackageManifestTag, std::int64_t(manifest.version.minor))
		|| !writer.write("manifest.patch", PackageManifestTag, std::int64_t(manifest.version.patch))
		|| !writer.write("manifest.flags", PackageManifestTag, std::int64_t(manifest.flags)))
		return fail(ManifestStatus::MissingField);
	for (std::size_t index = 0; index < manifest.dependencies.size(); ++index) {
		const PackageDependency& dependency = manifest.dependencies[index];
		if (dependency.name.empty())
			return fail(ManifestStatus::InvalidName);
		const std::string prefix = "dep." + std::to_string(index) + ".";
		if (!writer.write(prefix + "name", PackageDependencyTag, dependency.name)
			|| !writer.write(prefix + "min", PackageDependencyTag, dependency.minimum.toString())
			|| !writer.write(prefix + "max", PackageDependencyTag, dependency.hasMaximum
? dependency.maximum.toString() : std::string())
			|| !writer.write(prefix + "hasMax", PackageDependencyTag, dependency.hasMaximum))
			return fail(ManifestStatus::MissingField);
	}
	std::vector<ArchiveDependency> archiveDependencies;
	for (const PackageDependency& dependency : manifest.dependencies)
		archiveDependencies.push_back(ArchiveDependency { dependency.name, dependency.minimum.major });
	writer.setDependencies(std::move(archiveDependencies));
	if (status != nullptr)
		*status = ManifestStatus::Ok;
	return true;
}

std::optional<PackageManifest> readPackageManifest(const VersionedArchiveReader& reader,
		ManifestStatus* status)
{
	const auto fail = [status](ManifestStatus value) -> std::optional<PackageManifest> {
		if (status != nullptr)
			*status = value;
		return std::nullopt;
	};
	const ArchiveField* nameField = reader.find("manifest.name", PackageManifestTag);
	if (nameField == nullptr)
		return fail(ManifestStatus::MissingField);
	const auto* name = std::get_if<std::string>(&nameField->value);
	if (name == nullptr)
		return fail(ManifestStatus::InvalidName);
	PackageManifest manifest;
	manifest.name = *name;
	if (manifest.name.empty())
		return fail(ManifestStatus::InvalidName);
	const auto readInt = [&reader](const char* field, std::int64_t fallback) {
		return reader.readInt(field, PackageManifestTag, fallback);
	};
	manifest.version.major = static_cast<std::uint16_t>(readInt("manifest.major", 1));
	manifest.version.minor = static_cast<std::uint16_t>(readInt("manifest.minor", 0));
	manifest.version.patch = static_cast<std::uint16_t>(readInt("manifest.patch", 0));
	manifest.flags = static_cast<std::uint32_t>(readInt("manifest.flags", 0));
	for (std::size_t index = 0;; ++index) {
		const std::string prefix = "dep." + std::to_string(index) + ".";
		if (reader.find(prefix + "name", PackageDependencyTag) == nullptr)
			break;
		PackageDependency dependency;
		dependency.name = reader.readString(prefix + "name", PackageDependencyTag);
		const std::string minimum = reader.readString(prefix + "min", PackageDependencyTag);
		const auto parsedMinimum = parsePackageVersion(minimum);
		if (!parsedMinimum)
			return fail(ManifestStatus::InvalidVersion);
		dependency.minimum = *parsedMinimum;
		dependency.hasMaximum = reader.readBool(prefix + "hasMax", PackageDependencyTag, false);
		if (dependency.hasMaximum) {
			const auto parsedMaximum = parsePackageVersion(
reader.readString(prefix + "max", PackageDependencyTag));
			if (!parsedMaximum)
				return fail(ManifestStatus::InvalidVersion);
			dependency.maximum = *parsedMaximum;
		}
		if (dependency.name.empty())
			return fail(ManifestStatus::InvalidName);
		manifest.dependencies.push_back(std::move(dependency));
	}
	if (status != nullptr)
		*status = ManifestStatus::Ok;
	return manifest;
}

} // namespace Io
} // namespace Elv
