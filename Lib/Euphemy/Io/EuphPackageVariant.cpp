#include <Euphemy/Io/EuphPackageVariant.hpp>
#include <Elvavena/Util/Core/ElvStringUtil.hpp>
#include <algorithm>
#include <charconv>
#include <unordered_set>

namespace Euph {
namespace Io {

namespace {

std::string lowerAsciiCopy(std::string_view text)
{
	std::string out(text);
	Elv::Util::asciiLower(out);
	return out;
}

bool equalsIgnoreCase(std::string_view a, std::string_view b)
{
	return Elv::Util::equalsIgnoreCaseAscii(a, b);
}

std::optional<std::int32_t> parseSignedInt(std::string_view text)
{
	std::int32_t value = 0;
	const char* begin = text.data();
	const char* end = begin + text.size();
	const auto [ptr, ec] = std::from_chars(begin, end, value);
	if (ec != std::errc {} || ptr != end)
		return std::nullopt;
	return value;
}

std::string fieldText(const Elv::Io::ArchiveField& field)
{
	if (const auto* str = std::get_if<std::string>(&field.value)) {
		return *str;
	}
	if (const auto* bytes = std::get_if<std::vector<std::byte>>(&field.value)) {
		std::string out;
		out.reserve(bytes->size());
		for (const std::byte b : *bytes) {
			if (b == std::byte { 0 })
				break;
			out.push_back(static_cast<char>(std::to_integer<unsigned char>(b)));
		}
		return out;
	}
	return {};
}

std::optional<TextureTargetProfile> profileFromCandidate(std::string_view path,
		const PackageVariantProfile& profile)
{
	for (const TextureTargetProfile tex : profile.supportedTextures) {
		const std::string_view name = textureTargetProfileName(tex);
		const std::string prefix = std::string("variants/") + std::string(name) + "/";
		if (path.starts_with(prefix))
			return tex;
		const std::string infix = std::string(".") + std::string(name) + ".";
		if (path.find(infix) != std::string_view::npos)
			return tex;
		if (tex == TextureTargetProfile::BC && path.ends_with(".dds"))
			return tex;
		if (tex == TextureTargetProfile::ETC2 && path.ends_with(".pkm"))
			return tex;
		if (tex == TextureTargetProfile::ASTC && path.ends_with(".astc"))
			return tex;
	}
	return std::nullopt;
}

void pushUnique(std::vector<std::string>& out, std::unordered_set<std::string>& seen,
		std::string value)
{
	if (value.empty())
		return;
	if (seen.insert(value).second)
		out.push_back(std::move(value));
}

} // namespace

std::string_view textureTargetProfileName(TextureTargetProfile profile) noexcept
{
	switch (profile) {
		case TextureTargetProfile::Uncompressed: return "uncompressed";
		case TextureTargetProfile::BC: return "bc";
		case TextureTargetProfile::ETC2: return "etc2";
		case TextureTargetProfile::ASTC: return "astc";
	}
	return "uncompressed";
}

std::optional<TextureTargetProfile> parseTextureTargetProfile(std::string_view text) noexcept
{
	if (Elv::Util::equalsIgnoreCaseAscii(text, "uncompressed")
		|| Elv::Util::equalsIgnoreCaseAscii(text, "raw")
		|| Elv::Util::equalsIgnoreCaseAscii(text, "rgba")) {
		return TextureTargetProfile::Uncompressed;
	}
	if (Elv::Util::equalsIgnoreCaseAscii(text, "bc")
		|| Elv::Util::equalsIgnoreCaseAscii(text, "bcn")
		|| Elv::Util::equalsIgnoreCaseAscii(text, "dxt")
		|| Elv::Util::equalsIgnoreCaseAscii(text, "s3tc")) {
		return TextureTargetProfile::BC;
	}
	if (Elv::Util::equalsIgnoreCaseAscii(text, "etc2")
		|| Elv::Util::equalsIgnoreCaseAscii(text, "etc")
		|| Elv::Util::equalsIgnoreCaseAscii(text, "eac")) {
		return TextureTargetProfile::ETC2;
	}
	if (Elv::Util::equalsIgnoreCaseAscii(text, "astc")) {
		return TextureTargetProfile::ASTC;
	}
	return std::nullopt;
}

PackageVariantDescriptor describePackageVariant(const PackageArchiveReader& archive)
{
	PackageVariantDescriptor desc;
	for (const Elv::Io::ArchiveField& field : archive.manifestFields()) {
		if (field.name == PackageVariantPlatformTag) {
			desc.platform = lowerAsciiCopy(fieldText(field));
		} else if (field.name == PackageVariantApiTag) {
			desc.graphicsApi = lowerAsciiCopy(fieldText(field));
		} else if (field.name == PackageVariantTextureTag) {
			desc.textureProfile = parseTextureTargetProfile(fieldText(field));
		} else if (field.name == PackageVariantQualityTag) {
			desc.qualityTier = lowerAsciiCopy(fieldText(field));
		} else if (field.name == PackageVariantPriorityTag) {
			if (const auto* i = std::get_if<std::int64_t>(&field.value)) {
				desc.priority = static_cast<std::int32_t>(*i);
			} else if (const auto parsed = parseSignedInt(fieldText(field))) {
				desc.priority = *parsed;
			}
		}
	}
	return desc;
}

void PackageVariantResolver::addArchive(std::string id, const PackageArchiveReader* archive)
{
	if (id.empty() || archive == nullptr)
		return;
	const PackageVariantDescriptor desc = describePackageVariant(*archive);
	for (Entry& entry : archives_) {
		if (entry.id == id) {
			entry.archive = archive;
			entry.descriptor = desc;
			return;
		}
	}
	archives_.push_back(Entry { std::move(id), archive, desc, nextOrder_++ });
}

bool PackageVariantResolver::removeArchive(std::string_view id)
{
	const auto it = std::find_if(archives_.begin(), archives_.end(),
		[id](const Entry& entry) { return entry.id == id; });
	if (it == archives_.end())
		return false;
	archives_.erase(it);
	return true;
}

void PackageVariantResolver::clear() noexcept
{
	archives_.clear();
}

std::vector<std::string> PackageVariantResolver::candidatePaths(std::string_view logicalPath,
		const PackageVariantProfile& profile)
{
	std::vector<std::string> result;
	if (logicalPath.empty())
		return result;
	std::unordered_set<std::string> seen;

	const std::size_t slash = logicalPath.rfind('/');
	const std::size_t dot = logicalPath.rfind('.');
	const bool hasExtension = dot != std::string_view::npos
		&& (slash == std::string_view::npos || dot > slash);
	const std::string_view stem = hasExtension ? logicalPath.substr(0, dot) : logicalPath;
	const std::string_view ext = hasExtension ? logicalPath.substr(dot) : std::string_view {};

	for (const TextureTargetProfile tex : profile.supportedTextures) {
		const std::string_view name = textureTargetProfileName(tex);
		pushUnique(result, seen,
			std::string("variants/") + std::string(name) + "/" + std::string(logicalPath));
		if (hasExtension) {
			pushUnique(result, seen,
				std::string(stem) + "." + std::string(name) + std::string(ext));
			switch (tex) {
				case TextureTargetProfile::BC:
					pushUnique(result, seen, std::string(stem) + ".dds");
					pushUnique(result, seen, std::string(stem) + ".ktx2");
					break;
				case TextureTargetProfile::ETC2:
					pushUnique(result, seen, std::string(stem) + ".ktx2");
					pushUnique(result, seen, std::string(stem) + ".pkm");
					break;
				case TextureTargetProfile::ASTC:
					pushUnique(result, seen, std::string(stem) + ".ktx2");
					pushUnique(result, seen, std::string(stem) + ".astc");
					break;
				case TextureTargetProfile::Uncompressed:
					break;
			}
		}
	}
	pushUnique(result, seen, std::string(logicalPath));
	return result;
}

std::vector<ResolvedPackageArchive> PackageVariantResolver::selectArchives(
		const PackageVariantProfile& profile) const
{
	struct Scored {
		ResolvedPackageArchive resolved;
		std::size_t order = 0;
	};
	std::vector<Scored> selected;
	selected.reserve(archives_.size());

	for (const Entry& entry : archives_) {
		if (entry.archive == nullptr)
			continue;
		const PackageVariantDescriptor& d = entry.descriptor;
		int score = 0;

		if (!d.platform.empty()) {
			if (!profile.platform.empty() && !equalsIgnoreCase(d.platform, profile.platform))
				continue;
			if (!profile.platform.empty())
				score += 1000;
		}
		if (!d.graphicsApi.empty()) {
			if (!profile.graphicsApi.empty()
				&& !equalsIgnoreCase(d.graphicsApi, profile.graphicsApi))
				continue;
			if (!profile.graphicsApi.empty())
				score += 500;
		}
		if (!d.qualityTier.empty()) {
			if (!profile.qualityTier.empty()
				&& !equalsIgnoreCase(d.qualityTier, profile.qualityTier))
				continue;
			if (!profile.qualityTier.empty())
				score += 100;
		}
		if (d.textureProfile.has_value()) {
			if (!profile.supportedTextures.empty()) {
				const auto found = std::find(profile.supportedTextures.begin(),
					profile.supportedTextures.end(), *d.textureProfile);
				if (found == profile.supportedTextures.end())
					continue;
				const std::size_t rank =
					static_cast<std::size_t>(found - profile.supportedTextures.begin());
				const int bonus = std::max(0, 400 - static_cast<int>(rank) * 50);
				score += bonus;
			}
		}
		score += d.priority;
		selected.push_back(Scored {
			ResolvedPackageArchive { entry.id, entry.archive, d, score },
			entry.order
		});
	}

	std::sort(selected.begin(), selected.end(), [](const Scored& a, const Scored& b) {
		if (a.resolved.score != b.resolved.score)
			return a.resolved.score > b.resolved.score;
		return a.order < b.order;
	});

	std::vector<ResolvedPackageArchive> out;
	out.reserve(selected.size());
	for (Scored& item : selected)
		out.push_back(std::move(item.resolved));
	return out;
}

std::optional<ResolvedPackageEntry> PackageVariantResolver::resolveEntry(
		std::string_view logicalPath, const PackageVariantProfile& profile) const
{
	if (logicalPath.empty())
		return std::nullopt;
	const std::vector<ResolvedPackageArchive> orderedArchives = selectArchives(profile);
	if (orderedArchives.empty())
		return std::nullopt;
	const std::vector<std::string> candidates = candidatePaths(logicalPath, profile);

	// Prefer explicit texture-profile matches across compatible archives before generic fallback.
	for (const ResolvedPackageArchive& archive : orderedArchives) {
		for (const std::string& candidate : candidates) {
			if (const PackageArchiveEntry* entry = archive.archive->find(candidate)) {
				ResolvedPackageEntry resolved;
				resolved.archiveId = archive.id;
				resolved.archive = archive.archive;
				resolved.entry = entry;
				resolved.resolvedPath = candidate;
				const auto candidateProfile = profileFromCandidate(candidate, profile);
				resolved.textureProfile = candidateProfile.has_value()
					? candidateProfile
					: archive.descriptor.textureProfile;
				return resolved;
			}
		}
	}
	return std::nullopt;
}

PackageArchiveStatus PackageVariantResolver::openEntryDevice(std::string_view logicalPath,
		const PackageVariantProfile& profile, std::unique_ptr<Elv::Io::Device>& out,
		std::string* resolvedPath, std::string* message) const
{
	const std::optional<ResolvedPackageEntry> resolved = resolveEntry(logicalPath, profile);
	if (!resolved.has_value() || resolved->archive == nullptr) {
		if (message)
			*message = "no matching variant archive entry for '" + std::string(logicalPath) + "'";
		return PackageArchiveStatus::BadLayout;
	}
	if (resolvedPath)
		*resolvedPath = resolved->resolvedPath;
	return resolved->archive->openEntryDevice(resolved->resolvedPath, out, message);
}

} // namespace Io
} // namespace Euph
