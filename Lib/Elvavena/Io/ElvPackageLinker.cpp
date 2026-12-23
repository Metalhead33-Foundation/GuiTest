#include <Elvavena/Io/ElvPackageLinker.hpp>
#include <algorithm>

namespace Elv {
namespace Io {

bool PackageResolver::addPackage(PackageManifest manifest)
{
	if (manifest.name.empty() || find(manifest.name) != nullptr)
		return false;
	packages_.push_back(std::move(manifest));
	return true;
}

const PackageManifest* PackageResolver::find(std::string_view name) const noexcept
{
	for (const PackageManifest& manifest : packages_)
		if (manifest.name == name)
			return &manifest;
	return nullptr;
}

bool PackageResolver::visit(const std::string& name, std::vector<std::string>& order,
		std::vector<std::string>& visiting, std::vector<std::string>& done,
		std::string& error) const
{
	if (std::find(done.begin(), done.end(), name) != done.end())
		return true;
	if (std::find(visiting.begin(), visiting.end(), name) != visiting.end()) {
		error = "dependency cycle involving '" + name + "'";
		return false;
	}
	const PackageManifest* manifest = find(name);
	if (manifest == nullptr) {
		error = "missing package '" + name + "'";
		return false;
	}
	visiting.push_back(name);
	for (const PackageDependency& dependency : manifest->dependencies) {
		const PackageManifest* resolved = find(dependency.name);
		if (resolved == nullptr) {
			error = "missing dependency '" + dependency.name + "' required by '" + name + "'";
			return false;
		}
		if (!versionInRange(resolved->version, dependency)) {
			error = "package '" + dependency.name + "' version " + resolved->version.toString()
				+ " is outside the range required by '" + name + "'";
			return false;
		}
		if (!visit(dependency.name, order, visiting, done, error))
			return false;
	}
	visiting.pop_back();
	done.push_back(name);
	order.push_back(name);
	return true;
}

bool PackageResolver::resolve(std::string_view root, std::vector<std::string>& order,
		std::string& error) const
{
	order.clear();
	error.clear();
	std::vector<std::string> visiting;
	std::vector<std::string> done;
	return visit(std::string(root), order, visiting, done, error);
}

bool PackageResolver::resolveAll(std::vector<std::string>& order, std::string& error) const
{
	order.clear();
	error.clear();
	std::vector<std::string> names;
	for (const PackageManifest& manifest : packages_)
		names.push_back(manifest.name);
	std::sort(names.begin(), names.end());
	std::vector<std::string> visiting;
	std::vector<std::string> done;
	for (const std::string& name : names)
		if (!visit(name, order, visiting, done, error))
			return false;
	return true;
}

PackageLinker::PackageLinker(const VersionedArchiveReader& reader) noexcept : reader_(&reader)
{
}

const std::string& PackageLinker::packageName() const noexcept
{
	static const std::string empty;
	return reader_ != nullptr ? reader_->packageName() : empty;
}

std::uint16_t PackageLinker::packageVersion() const noexcept
{
	return reader_ != nullptr ? reader_->minorVersion() : 0u;
}

bool PackageLinker::hasField(std::string_view name, std::uint32_t tag) const noexcept
{
	return reader_ != nullptr && reader_->find(name, tag) != nullptr;
}

std::optional<ArchiveValue> PackageLinker::field(std::string_view name, std::uint32_t tag) const
{
	return reader_ != nullptr ? reader_->get(name, tag) : std::nullopt;
}

std::vector<std::string> PackageLinker::fieldNames() const
{
	std::vector<std::string> names;
	if (reader_ == nullptr)
		return names;
	for (const ArchiveField& field : reader_->fields()) {
		if (std::find(names.begin(), names.end(), field.name) == names.end())
			names.push_back(field.name);
	}
	return names;
}

std::optional<PackageManifest> PackageLinker::manifest() const
{
	if (reader_ == nullptr)
		return std::nullopt;
	return readPackageManifest(*reader_);
}

} // namespace Io
} // namespace Elv
