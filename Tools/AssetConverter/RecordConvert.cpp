/**
 * @file RecordConvert.cpp
 * @brief The four records' file I/O and the glTF/Assimp-to-record half of the converter.
 *
 * The records are the frozen files of [`docs/ASSET_PIPELINE.md`](../../docs/ASSET_PIPELINE.md)
 * §2.3.6: `.lskel` (master skeleton), `.lskin` (skin), `.lmorph` (morph set) and `.lanim`
 * (clip). Every file is read and written through the runtime's own reader and writer
 * (`Lotte/Asset/Lte*Format.hpp`), so a file this tool writes is one `Lib/Lotte` accepts, and
 * every record is cross-checked against what the importer can build: the skin's joint list is
 * the name form of `GltfSkin::joints`, its bind matrices come from
 * `Asset::readInverseBindMatrices`, and a morph record wraps the `Gfx::MorphTargetSet`
 * `Asset::buildMorphTargetSet` produces.
 */
#include "AssetConvert.hpp"
#include <Lotte/Asset/LteGltfIO.hpp>
#include <Lotte/Asset/LteGltfMesh.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <assimp/scene.h>
#include <cmath>
#include <fstream>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace AssetConvert {

namespace fs = std::filesystem;

// ---------------------------------------------------------------------------------------
// File plumbing: every record goes through the runtime's reader and writer
// ---------------------------------------------------------------------------------------

std::optional<Lotte::Asset::SkeletonRecord> loadSkeleton(const fs::path& path, std::string& error)
{
	std::vector<std::byte> bytes = readFileBytes(path);
	if (bytes.empty()) {
		error = "cannot read '" + path.string() + "'";
		return std::nullopt;
	}
	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ, std::move(bytes));
	const Lotte::Asset::SkeletonReadResult result = Lotte::Asset::readSkeletonRecord(device);
	if (!result.ok()) {
		error = "'" + path.string() + "': " + result.message;
		return std::nullopt;
	}
	return result.record;
}

bool saveSkeleton(const fs::path& path, const Lotte::Asset::SkeletonRecord& record,
				  std::string& error)
{
	Euph::Io::MemoryDevice device(Elv::Io::Mode::WRITE);
	const Lotte::Asset::RecordWriteResult result = Lotte::Asset::writeSkeletonRecord(device, record);
	if (!result.ok()) {
		error = "'" + path.string() + "': " + result.message;
		return false;
	}
	std::vector<std::byte> bytes;
	device.yield(bytes);
	if (!writeFileBytes(path, bytes)) {
		error = "cannot write '" + path.string() + "'";
		return false;
	}
	return true;
}

std::optional<Lotte::Asset::SkinRecord> loadSkin(const fs::path& path, std::string& error)
{
	std::vector<std::byte> bytes = readFileBytes(path);
	if (bytes.empty()) {
		error = "cannot read '" + path.string() + "'";
		return std::nullopt;
	}
	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ, std::move(bytes));
	const Lotte::Asset::SkinReadResult result = Lotte::Asset::readSkinRecord(device);
	if (!result.ok()) {
		error = "'" + path.string() + "': " + result.message;
		return std::nullopt;
	}
	return result.record;
}

bool saveSkin(const fs::path& path, const Lotte::Asset::SkinRecord& record, std::string& error)
{
	Euph::Io::MemoryDevice device(Elv::Io::Mode::WRITE);
	const Lotte::Asset::RecordWriteResult result = Lotte::Asset::writeSkinRecord(device, record);
	if (!result.ok()) {
		error = "'" + path.string() + "': " + result.message;
		return false;
	}
	std::vector<std::byte> bytes;
	device.yield(bytes);
	if (!writeFileBytes(path, bytes)) {
		error = "cannot write '" + path.string() + "'";
		return false;
	}
	return true;
}

std::optional<Lotte::Asset::MorphRecord> loadMorph(const fs::path& path, std::string& error)
{
	std::vector<std::byte> bytes = readFileBytes(path);
	if (bytes.empty()) {
		error = "cannot read '" + path.string() + "'";
		return std::nullopt;
	}
	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ, std::move(bytes));
	const Lotte::Asset::MorphReadResult result = Lotte::Asset::readMorphRecord(device);
	if (!result.ok()) {
		error = "'" + path.string() + "': " + result.message;
		return std::nullopt;
	}
	return result.record;
}

bool saveMorph(const fs::path& path, const Lotte::Asset::MorphRecord& record, std::string& error)
{
	Euph::Io::MemoryDevice device(Elv::Io::Mode::WRITE);
	const Lotte::Asset::RecordWriteResult result = Lotte::Asset::writeMorphRecord(device, record);
	if (!result.ok()) {
		error = "'" + path.string() + "': " + result.message;
		return false;
	}
	std::vector<std::byte> bytes;
	device.yield(bytes);
	if (!writeFileBytes(path, bytes)) {
		error = "cannot write '" + path.string() + "'";
		return false;
	}
	return true;
}

std::optional<Lotte::Asset::ClipRecord> loadClip(const fs::path& path, std::string& error)
{
	std::vector<std::byte> bytes = readFileBytes(path);
	if (bytes.empty()) {
		error = "cannot read '" + path.string() + "'";
		return std::nullopt;
	}
	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ, std::move(bytes));
	const Lotte::Asset::ClipReadResult result = Lotte::Asset::readClipRecord(device);
	if (!result.ok()) {
		error = "'" + path.string() + "': " + result.message;
		return std::nullopt;
	}
	return result.record;
}

bool saveClip(const fs::path& path, const Lotte::Asset::ClipRecord& record, std::string& error)
{
	Euph::Io::MemoryDevice device(Elv::Io::Mode::WRITE);
	const Lotte::Asset::RecordWriteResult result = Lotte::Asset::writeClipRecord(device, record);
	if (!result.ok()) {
		error = "'" + path.string() + "': " + result.message;
		return false;
	}
	std::vector<std::byte> bytes;
	device.yield(bytes);
	if (!writeFileBytes(path, bytes)) {
		error = "cannot write '" + path.string() + "'";
		return false;
	}
	return true;
}

std::optional<Lotte::Asset::VisemeTrack> loadVisemeTrack(const fs::path& path, std::string& error)
{
	std::vector<std::byte> bytes = readFileBytes(path);
	if (bytes.empty()) {
		error = "cannot read '" + path.string() + "'";
		return std::nullopt;
	}
	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ, std::move(bytes));
	const Lotte::Asset::VisemeTrackReadResult result = Lotte::Asset::readVisemeTrack(device);
	if (!result.ok()) {
		error = "'" + path.string() + "': " + result.message;
		return std::nullopt;
	}
	return result.track;
}

bool saveVisemeTrack(const fs::path& path, const Lotte::Asset::VisemeTrack& track,
					 std::string& error)
{
	Euph::Io::MemoryDevice device(Elv::Io::Mode::WRITE);
	const Lotte::Asset::RecordWriteResult result = Lotte::Asset::writeVisemeTrack(device, track);
	if (!result.ok()) {
		error = "'" + path.string() + "': " + result.message;
		return false;
	}
	std::vector<std::byte> bytes;
	device.yield(bytes);
	if (!writeFileBytes(path, bytes)) {
		error = "cannot write '" + path.string() + "'";
		return false;
	}
	return true;
}

bool expandVisemes(const fs::path& trackPath, const fs::path& mapPath, const fs::path& morphPath,
				   const fs::path& output, const std::string& clipName, ConversionReport& report)
{
	std::string error;
	const std::optional<Lotte::Asset::VisemeTrack> track = loadVisemeTrack(trackPath, error);
	if (!track.has_value()) {
		report.error = error;
		return false;
	}
	Lotte::Asset::VisemeMap map;
	{
		std::ifstream input(mapPath);
		if (!input) {
			report.error = "cannot read '" + mapPath.string() + "'";
			return false;
		}
		std::vector<Lotte::Material::ScriptDiagnostic> diagnostics;
		if (!Lotte::Asset::parseVisemeMap(input, map, &diagnostics)) {
			report.error = "'" + mapPath.string() + "':"
				+ (diagnostics.empty() ? std::string(" parse failed")
									   : ": " + std::to_string(diagnostics.front().line)
											 + ": " + diagnostics.front().message);
			return false;
		}
	}
	const std::optional<Lotte::Asset::MorphRecord> morph = loadMorph(morphPath, error);
	if (!morph.has_value()) {
		report.error = error;
		return false;
	}
	const Lotte::Asset::ClipRecord clip
		= Lotte::Asset::expandVisemeTrack(*track, map, morph->set, clipName);
	if (clip.tracks.empty()) {
		report.error = "'" + trackPath.string() + "' expanded against '" + mapPath.string()
			+ "' produced no track: the track has no keys, or '" + morphPath.string()
			+ "' has no morph targets";
		return false;
	}
	if (!saveClip(output, clip, error)) {
		report.error = error;
		return false;
	}
	report.lines.push_back("wrote " + output.string() + " (" + clip.name + ", "
		+ std::to_string(clip.tracks.size()) + " track(s), "
		+ std::to_string(clip.tracks.front().keys.size()) + " key(s), "
		+ std::to_string(clip.tracks.front().keys.front().weights.size()) + " weight(s) per key)");
	return true;
}

bool writeRecords(const fs::path& directory, const std::string& stem, const ConvertedRecords& records,
				  ConversionReport& report)
{
	std::string error;
	if (records.skeleton.has_value()) {
		const fs::path file = directory / (stem + ".lskel");
		if (!saveSkeleton(file, *records.skeleton, error)) {
			report.error = error;
			return false;
		}
		report.lines.push_back("wrote " + file.string() + " ("
			+ std::to_string(records.skeleton->joints.size()) + " joint(s))");
	}
	for (std::size_t index = 0; index < records.skins.size(); ++index) {
		const fs::path file = directory / (stem + "_skin" + std::to_string(index) + ".lskin");
		if (!saveSkin(file, records.skins[index], error)) {
			report.error = error;
			return false;
		}
		report.lines.push_back("wrote " + file.string() + " (" + records.skins[index].name + ", "
			+ std::to_string(records.skins[index].joints.size()) + " joint(s))");
	}
	for (std::size_t index = 0; index < records.morphs.size(); ++index) {
		if (!records.morphs[index].has_value())
			continue;
		const fs::path file = directory / (stem + "_" + std::to_string(index) + ".lmorph");
		if (!saveMorph(file, *records.morphs[index], error)) {
			report.error = error;
			return false;
		}
		report.lines.push_back("wrote " + file.string() + " ("
			+ std::to_string(records.morphs[index]->set.targetCount()) + " target(s))");
	}
	for (std::size_t index = 0; index < records.clips.size(); ++index) {
		const fs::path file = directory / (stem + "_clip" + std::to_string(index) + ".lanim");
		if (!saveClip(file, records.clips[index], error)) {
			report.error = error;
			return false;
		}
		report.lines.push_back("wrote " + file.string() + " ("
			+ std::to_string(records.clips[index].tracks.size()) + " track(s))");
	}
	return true;
}

// ---------------------------------------------------------------------------------------
// glTF 2.0 -> the four records
// ---------------------------------------------------------------------------------------

namespace {

/// @brief Every node's unique name and its parent link, built once per document.
struct NodeTable {
	std::vector<std::string> names;   ///< One unique, non-empty name per node.
	std::vector<std::int32_t> parent; ///< Parent node index, or `-1` for a root.
};

/// @brief Builds the name and parent tables of a document's node tree.
/// @param asset Imported document.
/// @return The table; a nameless node is `node_<index>`, a duplicate gets `#<index>`.
NodeTable nodeTableOf(const Lotte::Asset::GltfAsset& asset)
{
	NodeTable table;
	const std::size_t count = asset.nodes.size();
	table.names.resize(count);
	table.parent.assign(count, -1);
	for (std::size_t index = 0; index < count; ++index) {
		table.names[index] = asset.nodes[index].name.empty()
			? "node_" + std::to_string(index) : asset.nodes[index].name;
		for (const std::uint32_t child : asset.nodes[index].children) {
			if (child < count)
				table.parent[child] = static_cast<std::int32_t>(index);
		}
	}
	std::unordered_set<std::string> seen;
	for (std::size_t index = 0; index < count; ++index) {
		if (!seen.insert(table.names[index]).second)
			table.names[index] += "#" + std::to_string(index);
	}
	return table;
}

/// @brief Builds the master skeleton of a document that has skins.
/// @param asset Imported document.
/// @param table Node names and parents.
/// @param name Skeleton identity.
/// @return The record, or `std::nullopt` when the document has no skin.
std::optional<Lotte::Asset::SkeletonRecord> skeletonOf(const Lotte::Asset::GltfAsset& asset,
													   const NodeTable& table, const std::string& name)
{
	if (asset.skins.empty())
		return std::nullopt;
	std::vector<bool> needed(asset.nodes.size(), false);
	const auto mark = [&](std::uint32_t node) {
		while (node < asset.nodes.size() && !needed[node]) {
			needed[node] = true;
			const std::int32_t parent = table.parent[node];
			if (parent < 0)
				break;
			node = static_cast<std::uint32_t>(parent);
		}
	};
	for (const Lotte::Asset::GltfSkin& skin : asset.skins) {
		for (const std::uint32_t joint : skin.joints)
			mark(joint);
		if (skin.skeleton < asset.nodes.size())
			mark(skin.skeleton);
	}

	Lotte::Asset::SkeletonRecord record;
	record.name = name;
	std::vector<std::int32_t> jointIndex(asset.nodes.size(), -1);
	const auto visit = [&](auto&& self, std::uint32_t node) -> void {
		jointIndex[node] = static_cast<std::int32_t>(record.joints.size());
		const Lotte::Asset::GltfNode& source = asset.nodes[node];
		Lotte::Asset::SkeletonJoint joint;
		joint.name = table.names[node];
		joint.parent = table.parent[node] >= 0 ? jointIndex[table.parent[node]] : -1;
		joint.restTranslation = source.translation;
		joint.restRotation = source.rotation;
		joint.restScale = source.scale;
		record.joints.push_back(std::move(joint));
		for (const std::uint32_t child : source.children) {
			if (child < needed.size() && needed[child])
				self(self, child);
		}
	};
	for (std::size_t index = 0; index < needed.size(); ++index) {
		if (!needed[index])
			continue;
		const std::int32_t parent = table.parent[index];
		if (parent >= 0 && needed[static_cast<std::size_t>(parent)])
			continue;
		visit(visit, static_cast<std::uint32_t>(index));
	}
	std::int32_t roots = 0;
	std::int32_t onlyRoot = -1;
	for (std::size_t index = 0; index < needed.size(); ++index) {
		if (!needed[index] || table.parent[index] >= 0)
			continue;
		++roots;
		onlyRoot = jointIndex[index];
	}
	if (asset.skins.front().skeleton < asset.nodes.size()
		&& jointIndex[asset.skins.front().skeleton] >= 0)
		record.rootJoint = jointIndex[asset.skins.front().skeleton];
	else if (roots == 1)
		record.rootJoint = onlyRoot;
	return record;
}

/// @brief Builds one skin record per glTF skin.
/// @param asset Imported document with its buffer bytes.
/// @param table Node names.
/// @param skeletonName Master skeleton the skins are resolved against.
/// @param report Receives a line per unreadable bind array or oversized skin.
/// @return The skins that fit the joint channel's budget.
std::vector<Lotte::Asset::SkinRecord> skinsOf(const Lotte::Asset::GltfAsset& asset,
											  const NodeTable& table,
											  const std::string& skeletonName,
											  ConversionReport& report)
{
	std::vector<Lotte::Asset::SkinRecord> skins;
	std::unordered_set<std::string> used;
	for (std::size_t index = 0; index < asset.skins.size(); ++index) {
		const Lotte::Asset::GltfSkin& source = asset.skins[index];
		Lotte::Asset::SkinRecord record;
		record.name = source.name.empty() ? "skin_" + std::to_string(index) : source.name;
		if (!used.insert(record.name).second) {
			record.name += "#" + std::to_string(index);
			used.insert(record.name);
		}
		record.skeleton = skeletonName;
		if (source.joints.size() > Lotte::Asset::SkinJointLimit) {
			report.lines.push_back("skin '" + record.name + "': "
				+ std::to_string(source.joints.size())
				+ " joints exceed the 256-joint channel budget; split the mesh (skin dropped)");
			continue;
		}
		for (const std::uint32_t joint : source.joints) {
			if (joint < table.names.size()) {
				record.joints.push_back(table.names[joint]);
			} else {
				record.joints.push_back("node_" + std::to_string(joint));
				report.lines.push_back("skin '" + record.name + "': joint node "
					+ std::to_string(joint) + " is out of range");
			}
		}
		std::vector<glm::mat4> binds;
		std::string error;
		if (!Lotte::Asset::readInverseBindMatrices(asset, static_cast<std::uint32_t>(index),
												   binds, &error)) {
			report.lines.push_back("skin '" + record.name + "': " + error
				+ "; its bind matrices were dropped (identity)");
		} else if (!binds.empty()) {
			record.inverseBindMatrices = std::move(binds);
		}
		skins.push_back(std::move(record));
	}
	return skins;
}

/// @brief Builds one morph record per primitive that has targets.
/// @param asset Imported document with its buffer bytes.
/// @param meshes Built meshes, in `buildMeshes` order.
/// @param report Receives a line per failure or minted target name.
/// @return Records index-aligned with @p meshes; an empty slot is a primitive without targets.
std::vector<std::optional<Lotte::Asset::MorphRecord>> morphsOf(
	const Lotte::Asset::GltfAsset& asset, const std::vector<Lotte::Gfx::MeshData>& meshes,
	ConversionReport& report)
{
	std::vector<std::optional<Lotte::Asset::MorphRecord>> morphs(meshes.size());
	std::size_t index = 0;
	for (std::uint32_t mesh = 0; mesh < asset.meshes.size(); ++mesh) {
		for (std::uint32_t primitive = 0;
			 primitive < asset.meshes[mesh].primitives.size() && index < meshes.size();
			 ++primitive, ++index) {
			if (asset.meshes[mesh].primitives[primitive].targets.empty())
				continue;
			Lotte::Gfx::MorphTargetSet built;
			std::string error;
			if (!Lotte::Asset::buildMorphTargetSet(asset, mesh, primitive, built, &error)) {
				report.lines.push_back("morph of mesh " + std::to_string(mesh) + " primitive "
					+ std::to_string(primitive) + ": " + error + " (targets dropped)");
				continue;
			}
			std::vector<Lotte::Gfx::MorphTarget> targets(built.targets().begin(),
														 built.targets().end());
			const std::vector<float> weights(built.weights().begin(), built.weights().end());
			std::unordered_set<std::string> used;
			for (std::size_t target = 0; target < targets.size(); ++target) {
				if (targets[target].name.empty()) {
					targets[target].name = "target_" + std::to_string(target);
					report.lines.push_back("morph '" + meshes[index].name() + "': target "
						+ std::to_string(target) + " has no extras.targetNames entry; named '"
						+ targets[target].name + "'");
				}
				if (!used.insert(targets[target].name).second) {
					targets[target].name += "#" + std::to_string(target);
					used.insert(targets[target].name);
				}
			}
			Lotte::Asset::MorphRecord record;
			record.name = meshes[index].name();
			record.meshName = meshes[index].name();
			record.baseHash = Lotte::Asset::morphBaseHash(meshes[index]);
			record.set.setVertexCount(built.vertexCount());
			for (std::size_t target = 0; target < targets.size(); ++target) {
				if (!record.set.addTarget(std::move(targets[target]), weights[target]))
					report.lines.push_back("morph '" + record.name + "': target "
						+ std::to_string(target) + " was dropped (inconsistent deltas)");
			}
			morphs[index] = std::move(record);
		}
	}
	return morphs;
}

} // namespace

namespace {

/// @brief Builds one clip record per glTF animation, reporting every dropped or baked channel.
std::vector<Lotte::Asset::ClipRecord> clipsOf(
	const Lotte::Asset::GltfAsset& asset, const NodeTable& table,
	const std::unordered_set<std::string>& skeletonJoints,
	const std::map<std::pair<std::uint32_t, std::uint32_t>, std::string>& morphNames,
	ConversionReport& report)
{
	using Lotte::Asset::GltfAnimationInterpolation;
	using Lotte::Asset::GltfAnimationPath;
	std::vector<Lotte::Asset::ClipRecord> clips;
	std::unordered_set<std::string> used;
	for (std::size_t clipIndex = 0; clipIndex < asset.animationClips.size(); ++clipIndex) {
		const Lotte::Asset::GltfAnimationClip& source = asset.animationClips[clipIndex];
		Lotte::Asset::ClipRecord record;
		record.name = source.name.empty() ? "animation_" + std::to_string(clipIndex) : source.name;
		if (!used.insert(record.name).second) {
			record.name += "#" + std::to_string(clipIndex);
			used.insert(record.name);
		}
		bool reportedCubic = false;
		for (const Lotte::Asset::GltfAnimationChannel& channel : source.channels) {
			if (channel.node >= table.names.size()) {
				report.lines.push_back("clip '" + record.name + "': channel node "
					+ std::to_string(channel.node) + " is out of range (channel dropped)");
				continue;
			}
			const std::string& target = table.names[channel.node];
			const bool cubic = channel.interpolation == GltfAnimationInterpolation::CubicSpline;
			std::vector<float> times;
			std::vector<float> values;
			std::string error;
			if (!Lotte::Asset::readFloatAccessor(asset, channel.inputAccessor, times, &error)
				|| !Lotte::Asset::readFloatAccessor(asset, channel.outputAccessor, values, &error)) {
				report.lines.push_back("clip '" + record.name + "': " + error
					+ " (channel dropped)");
				continue;
			}
			if (times.empty() || values.empty())
				continue;
			if (cubic && !reportedCubic) {
				report.lines.push_back("clip '" + record.name
					+ "': CubicSpline keys were baked to linear keys (tangents dropped)");
				reportedCubic = true;
			}
			const std::size_t factor = cubic ? 3u : 1u;
			const Lotte::Asset::ClipInterpolation interpolation
				= channel.interpolation == GltfAnimationInterpolation::Step
				? Lotte::Asset::ClipInterpolation::Step : Lotte::Asset::ClipInterpolation::Linear;
			if (channel.path == GltfAnimationPath::Weights) {
				if (values.size() % (times.size() * factor) != 0) {
					report.lines.push_back("clip '" + record.name + "': weights channel of '"
						+ target + "' is not a key count times a target count (dropped)");
					continue;
				}
				const std::size_t weightCount = values.size() / (times.size() * factor);
				if (weightCount == 0)
					continue;
				const Lotte::Asset::GltfNode& node = asset.nodes[channel.node];
				if (node.mesh >= asset.meshes.size()) {
					report.lines.push_back("clip '" + record.name + "': weights channel on '"
						+ target + "' has no mesh (dropped)");
					continue;
				}
				bool matched = false;
				for (std::uint32_t primitive = 0;
					 primitive < asset.meshes[node.mesh].primitives.size(); ++primitive) {
					const auto found = morphNames.find({ node.mesh, primitive });
					if (found == morphNames.end())
						continue;
					if (asset.meshes[node.mesh].primitives[primitive].targets.size()
						!= weightCount)
						continue;
					matched = true;
					Lotte::Asset::ClipTrack track;
					track.target = found->second;
					track.path = Lotte::Asset::ClipPath::Weights;
					track.interpolation = interpolation;
					track.keys.resize(times.size());
					for (std::size_t key = 0; key < times.size(); ++key) {
						track.keys[key].time = times[key];
						track.keys[key].weights.resize(weightCount);
						const std::size_t base = cubic
							? key * 3u * weightCount + weightCount : key * weightCount;
						for (std::size_t lane = 0; lane < weightCount; ++lane)
							track.keys[key].weights[lane] = values[base + lane];
					}
					record.tracks.push_back(std::move(track));
				}
				if (!matched)
					report.lines.push_back("clip '" + record.name + "': weights channel on '"
						+ target + "' matches no morph record (dropped)");
				continue;
			}
			Lotte::Asset::ClipPath path = Lotte::Asset::ClipPath::Translation;
			std::size_t components = 0;
			switch (channel.path) {
			case GltfAnimationPath::Translation:
				path = Lotte::Asset::ClipPath::Translation;
				components = 3;
				break;
			case GltfAnimationPath::Rotation:
				path = Lotte::Asset::ClipPath::Rotation;
				components = 4;
				break;
			case GltfAnimationPath::Scale:
				path = Lotte::Asset::ClipPath::Scale;
				components = 3;
				break;
			default:
				report.lines.push_back("clip '" + record.name + "': channel path is not one "
					"this record carries (dropped)");
				continue;
			}
			if (!skeletonJoints.count(target)) {
				report.lines.push_back("clip '" + record.name + "': channel on '" + target
					+ "' addresses a node outside the skeleton (dropped)");
				continue;
			}
			if (values.size() < times.size() * components * factor) {
				report.lines.push_back("clip '" + record.name + "': channel output of '" + target
					+ "' is shorter than its key count (dropped)");
				continue;
			}
			Lotte::Asset::ClipTrack track;
			track.target = target;
			track.path = path;
			track.interpolation = interpolation;
			track.keys.resize(times.size());
			for (std::size_t key = 0; key < times.size(); ++key) {
				track.keys[key].time = times[key];
				const std::size_t base = (cubic ? key * 3u + 1u : key) * components;
				for (std::size_t lane = 0; lane < components; ++lane)
					track.keys[key].value[lane] = values[base + lane];
			}
			record.tracks.push_back(std::move(track));
		}
		for (const Lotte::Asset::ClipTrack& track : record.tracks) {
			if (!track.keys.empty() && track.keys.back().time > record.duration)
				record.duration = track.keys.back().time;
		}
		if (record.tracks.empty()) {
			report.lines.push_back("clip '" + record.name + "' has no usable channel; dropped");
			continue;
		}
		clips.push_back(std::move(record));
	}
	return clips;
}

} // namespace

ConvertedRecords gltfRecords(const Lotte::Asset::GltfAsset& asset,
							 const std::vector<Lotte::Gfx::MeshData>& meshes,
							 ConversionReport& report)
{
	ConvertedRecords records;
	const NodeTable table = nodeTableOf(asset);
	const std::string skeletonName = asset.name.empty() ? "skeleton" : asset.name;
	records.skeleton = skeletonOf(asset, table, skeletonName);
	if (records.skeleton.has_value())
		records.skins = skinsOf(asset, table, records.skeleton->name, report);
	records.morphs = morphsOf(asset, meshes, report);

	std::unordered_set<std::string> jointNames;
	if (records.skeleton.has_value()) {
		for (const Lotte::Asset::SkeletonJoint& joint : records.skeleton->joints)
			jointNames.insert(joint.name);
	}
	std::map<std::pair<std::uint32_t, std::uint32_t>, std::string> morphNames;
	std::size_t index = 0;
	for (std::uint32_t mesh = 0; mesh < asset.meshes.size(); ++mesh) {
		for (std::uint32_t primitive = 0;
			 primitive < asset.meshes[mesh].primitives.size() && index < records.morphs.size();
			 ++primitive, ++index) {
			if (records.morphs[index].has_value())
				morphNames.emplace(std::make_pair(mesh, primitive), records.morphs[index]->name);
		}
	}
	records.clips = clipsOf(asset, table, jointNames, morphNames, report);
	return records;
}

// ---------------------------------------------------------------------------------------
// Assimp scene -> the four records
// ---------------------------------------------------------------------------------------

namespace {

/// @brief One flattened Assimp node: unique name, parent index and local transform.
struct AssimpNode {
	std::string name;                    ///< Unique, non-empty name.
	std::int32_t parent = -1;            ///< Parent node index, or `-1`.
	glm::mat4 transform { 1.0f };        ///< Column-vector local transform.
	std::vector<std::uint32_t> children; ///< Child indices.
};

/// @brief An Assimp matrix as a `glm::mat4`.
/// @param source Assimp matrix.
/// @return The same matrix: Assimp multiplies as `m * v` with the translation in the fourth
///         column (`aiMatrix4x4 * aiVector3D`), so no transpose is involved.
glm::mat4 columnMatrix(const aiMatrix4x4& source)
{
	glm::mat4 result(1.0f);
	for (int row = 0; row < 4; ++row) {
		for (int column = 0; column < 4; ++column)
			result[column][row] = source[row][column];
	}
	return result;
}

/// @brief Decomposes a rigid local transform into translation, rotation and scale.
/// @param matrix Column-vector local transform.
/// @param translation Receives the translation (column 3).
/// @param rotation Receives the rotation quaternion.
/// @param scale Receives the scale (column lengths).
void decomposeTransform(const glm::mat4& matrix, glm::vec3& translation, glm::quat& rotation,
						glm::vec3& scale)
{
	translation = glm::vec3(matrix[3]);
	scale = glm::vec3(glm::length(glm::vec3(matrix[0])), glm::length(glm::vec3(matrix[1])),
					  glm::length(glm::vec3(matrix[2])));
	const auto axis = [&](glm::length_t column) {
		const float length = scale[column];
		return length > 1e-8f ? glm::vec3(matrix[column]) / length
			: glm::vec3(column == 0 ? 1.0f : 0.0f, column == 1 ? 1.0f : 0.0f,
						column == 2 ? 1.0f : 0.0f);
	};
	rotation = glm::quat_cast(glm::mat3(axis(0), axis(1), axis(2)));
}

/// @brief Flattens an Assimp node tree in pre-order.
void flattenNodes(const aiNode& node, std::int32_t parent, std::vector<AssimpNode>& nodes,
				  std::unordered_map<std::string, std::uint32_t>& byName)
{
	const std::uint32_t index = static_cast<std::uint32_t>(nodes.size());
	AssimpNode converted;
	const std::string base = node.mName.length > 0 ? std::string(node.mName.C_Str())
		: "node_" + std::to_string(index);
	converted.name = base;
	for (unsigned suffix = 0; byName.count(converted.name) != 0; ++suffix)
		converted.name = base + "#" + std::to_string(suffix);
	converted.parent = parent;
	converted.transform = columnMatrix(node.mTransformation);
	nodes.push_back(std::move(converted));
	byName.emplace(nodes[index].name, index);
	std::vector<std::uint32_t> children;
	for (unsigned child = 0; child < node.mNumChildren; ++child) {
		const std::uint32_t before = static_cast<std::uint32_t>(nodes.size());
		flattenNodes(*node.mChildren[child], static_cast<std::int32_t>(index), nodes, byName);
		children.push_back(before);
	}
	nodes[index].children = std::move(children);
}

/// @brief Every bone name the scene's meshes reference.
std::set<std::string> boneNamesOf(const aiScene& scene)
{
	std::set<std::string> names;
	for (unsigned mesh = 0; mesh < scene.mNumMeshes; ++mesh) {
		for (unsigned bone = 0; bone < scene.mMeshes[mesh]->mNumBones; ++bone)
			names.insert(scene.mMeshes[mesh]->mBones[bone]->mName.C_Str());
	}
	return names;
}

/// @brief Builds the master skeleton: the bones and their ancestor chain.
std::optional<Lotte::Asset::SkeletonRecord> skeletonOf(
	const aiScene& scene, const std::vector<AssimpNode>& nodes,
	const std::unordered_map<std::string, std::uint32_t>& byName, const std::string& name,
	ConversionReport& report)
{
	const std::set<std::string> bones = boneNamesOf(scene);
	if (bones.empty())
		return std::nullopt;
	std::vector<bool> needed(nodes.size(), false);
	bool any = false;
	for (const std::string& bone : bones) {
		const auto found = byName.find(bone);
		if (found == byName.end()) {
			report.lines.push_back("bone '" + bone
				+ "' names no scene node; the skeleton leaves it out");
			continue;
		}
		any = true;
		std::int32_t node = static_cast<std::int32_t>(found->second);
		while (node >= 0 && !needed[static_cast<std::size_t>(node)]) {
			needed[static_cast<std::size_t>(node)] = true;
			node = nodes[static_cast<std::size_t>(node)].parent;
		}
	}
	if (!any)
		return std::nullopt;

	Lotte::Asset::SkeletonRecord record;
	record.name = name;
	std::vector<std::int32_t> jointIndex(nodes.size(), -1);
	const auto visit = [&](auto&& self, std::uint32_t node) -> void {
		jointIndex[node] = static_cast<std::int32_t>(record.joints.size());
		Lotte::Asset::SkeletonJoint joint;
		joint.name = nodes[node].name;
		joint.parent = nodes[node].parent >= 0 ? jointIndex[nodes[node].parent] : -1;
		decomposeTransform(nodes[node].transform, joint.restTranslation, joint.restRotation,
						   joint.restScale);
		record.joints.push_back(std::move(joint));
		for (const std::uint32_t child : nodes[node].children) {
			if (needed[child])
				self(self, child);
		}
	};
	for (std::size_t index = 0; index < needed.size(); ++index) {
		if (!needed[index])
			continue;
		const std::int32_t parent = nodes[index].parent;
		if (parent >= 0 && needed[static_cast<std::size_t>(parent)])
			continue;
		visit(visit, static_cast<std::uint32_t>(index));
	}
	std::int32_t roots = 0;
	std::int32_t onlyRoot = -1;
	for (std::size_t index = 0; index < needed.size(); ++index) {
		if (!needed[index] || nodes[index].parent >= 0)
			continue;
		++roots;
		onlyRoot = jointIndex[index];
	}
	if (roots == 1)
		record.rootJoint = onlyRoot;
	return record;
}

/// @brief Builds one skin record per mesh that has bones.
std::vector<Lotte::Asset::SkinRecord> skinsOf(const aiScene& scene,
											  const std::vector<std::string>& meshNames,
											  const std::string& skeletonName,
											  ConversionReport& report)
{
	std::vector<Lotte::Asset::SkinRecord> skins;
	for (unsigned mesh = 0; mesh < scene.mNumMeshes && mesh < meshNames.size(); ++mesh) {
		const aiMesh& source = *scene.mMeshes[mesh];
		if (source.mNumBones == 0)
			continue;
		Lotte::Asset::SkinRecord record;
		record.name = meshNames[mesh] + "Skin";
		record.skeleton = skeletonName;
		if (source.mNumBones > Lotte::Asset::SkinJointLimit) {
			report.lines.push_back("skin '" + record.name + "': "
				+ std::to_string(source.mNumBones)
				+ " bones exceed the 256-joint channel budget (skin dropped)");
			continue;
		}
		for (unsigned bone = 0; bone < source.mNumBones; ++bone) {
			record.joints.push_back(source.mBones[bone]->mName.C_Str());
			record.inverseBindMatrices.push_back(columnMatrix(source.mBones[bone]->mOffsetMatrix));
		}
		skins.push_back(std::move(record));
	}
	return skins;
}

/// @brief Whether a matrix is close enough to the identity to skip transforming by it.
/// @param matrix Matrix to test.
/// @return True when every element is within 1e-5 of the identity's.
bool isIdentityTransform(const glm::mat4& matrix) noexcept
{
	for (glm::length_t column = 0; column < 4; ++column) {
		for (glm::length_t row = 0; row < 4; ++row) {
			if (std::abs(matrix[column][row] - (column == row ? 1.0f : 0.0f)) > 1e-5f)
				return false;
		}
	}
	return true;
}

/// @brief Rotates a morph target's deltas into world space.
/// @param target Target whose deltas are transformed in place.
/// @param world Column-vector world transform baked into the mesh's vertices.
///
/// A delta is a direction, so only the linear part applies - the translation the base vertices
/// received cancels out of `anim.mVertices - mVertices`. Normals take the inverse-transpose like
/// a normal does; they and the tangents are not renormalised, because a morph stores a delta,
/// not a unit vector (glTF's convention for blend-shape normal deltas is the same).
void transformMorphTarget(Lotte::Gfx::MorphTarget& target, const glm::mat4& world)
{
	const glm::mat3 linear(world);
	const glm::mat3 normalMatrix = glm::transpose(glm::inverse(linear));
	for (glm::fvec3& delta : target.positions)
		delta = linear * delta;
	for (glm::fvec3& delta : target.normals)
		delta = normalMatrix * delta;
	for (glm::fvec3& delta : target.tangents)
		delta = linear * delta;
}

/// @brief Builds one morph record per mesh whose `aiAnimMesh` targets exist.
/// @param scene Parsed scene.
/// @param meshes Built meshes, in `aiMesh` order.
/// @param meshWorlds World transform baked into each mesh's vertices, by mesh index.
/// @param report Receives a line per failure or renamed target.
/// @return Records index-aligned with @p meshes; an empty slot is a mesh without targets.
std::vector<std::optional<Lotte::Asset::MorphRecord>> morphsOf(
	const aiScene& scene, const std::vector<Lotte::Gfx::MeshData>& meshes,
	const std::vector<glm::mat4>& meshWorlds, ConversionReport& report)
{
	std::vector<std::optional<Lotte::Asset::MorphRecord>> morphs(meshes.size());
	for (unsigned mesh = 0; mesh < scene.mNumMeshes && mesh < meshes.size(); ++mesh) {
		const aiMesh& source = *scene.mMeshes[mesh];
		if (source.mNumAnimMeshes == 0)
			continue;
		const glm::mat4 world = mesh < meshWorlds.size() ? meshWorlds[mesh] : glm::mat4(1.0f);
		const bool bake = !isIdentityTransform(world);
		Lotte::Asset::MorphRecord record;
		record.name = meshes[mesh].name();
		record.meshName = meshes[mesh].name();
		record.baseHash = Lotte::Asset::morphBaseHash(meshes[mesh]);
		record.set.setVertexCount(source.mNumVertices);
		std::unordered_set<std::string> used;
		bool reportedWeight = false;
		for (unsigned target = 0; target < source.mNumAnimMeshes; ++target) {
			const aiAnimMesh& anim = *source.mAnimMeshes[target];
			if (anim.mNumVertices != source.mNumVertices) {
				report.lines.push_back("morph '" + record.name + "': target "
					+ std::to_string(target) + " has a different vertex count (dropped)");
				continue;
			}
			Lotte::Gfx::MorphTarget converted;
			converted.name = anim.mName.length > 0 ? anim.mName.C_Str()
				: "target_" + std::to_string(target);
			// Blender spells a shape key `<key>.<object>`; when the two halves agree, the key's own
			// name is the whole of it (`jawOpen.jawOpen` -> `jawOpen`).
			const std::size_t dot = converted.name.find('.');
			if (dot != std::string::npos && dot != 0 && converted.name.size() == dot * 2u + 1u
				&& converted.name.compare(0, dot, converted.name, dot + 1,
																			  std::string::npos) == 0) {
				const std::string normalised = converted.name.substr(0, dot);
				report.lines.push_back("morph '" + record.name + "': target name '"
					+ converted.name + "' normalised to '" + normalised + "'");
				converted.name = normalised;
			}
			for (unsigned suffix = 0; !used.insert(converted.name).second; ++suffix) {
				converted.name = "target_" + std::to_string(target) + "#"
					+ std::to_string(suffix + 1u);
			}
			// An Assimp anim mesh carries no rest-pose value: `aiAnimMesh::mWeight` is a default the
			// constructors set to 1, and a shape-key head imported with every target at 1 would be
			// deformed out of the rest pose before its first clip. Default 0 is the rest pose.
			const float weight = 0.0f;
			reportedWeight = reportedWeight || anim.mWeight != 0.0f;
			converted.minWeight = 0.0f;
			converted.maxWeight = 1.0f;
			converted.positions.reserve(source.mNumVertices);
			for (unsigned vertex = 0; vertex < source.mNumVertices; ++vertex) {
				const aiVector3D delta = anim.mVertices[vertex] - source.mVertices[vertex];
				converted.positions.emplace_back(delta.x, delta.y, delta.z);
			}
			if (anim.mNormals != nullptr && source.mNormals != nullptr) {
				converted.normals.reserve(source.mNumVertices);
				for (unsigned vertex = 0; vertex < source.mNumVertices; ++vertex) {
					const aiVector3D delta = anim.mNormals[vertex] - source.mNormals[vertex];
					converted.normals.emplace_back(delta.x, delta.y, delta.z);
				}
			}
			if (anim.mTangents != nullptr && source.mTangents != nullptr) {
				converted.tangents.reserve(source.mNumVertices);
				for (unsigned vertex = 0; vertex < source.mNumVertices; ++vertex) {
					const aiVector3D delta = anim.mTangents[vertex] - source.mTangents[vertex];
					converted.tangents.emplace_back(delta.x, delta.y, delta.z);
				}
			}
			if (bake)
				transformMorphTarget(converted, world);
			if (!record.set.addTarget(std::move(converted), weight))
				report.lines.push_back("morph '" + record.name + "': target "
					+ std::to_string(target) + " was dropped (inconsistent deltas)");
		}
		if (reportedWeight) {
			report.lines.push_back("morph '" + record.name
				+ "': Assimp reports a non-zero anim-mesh weight, which is not a rest-pose value; "
				   "the targets are exported at 0");
		}
		morphs[mesh] = std::move(record);
	}
	return morphs;
}

/// @brief Builds one clip record per `aiAnimation` (translation, rotation and scale channels).
std::vector<Lotte::Asset::ClipRecord> clipsOf(const aiScene& scene, ConversionReport& report)
{
	std::vector<Lotte::Asset::ClipRecord> clips;
	for (unsigned index = 0; index < scene.mNumAnimations; ++index) {
		const aiAnimation& source = *scene.mAnimations[index];
		const double ticks = source.mTicksPerSecond > 0.0 ? source.mTicksPerSecond : 1.0;
		Lotte::Asset::ClipRecord record;
		record.name = source.mName.length > 0 ? source.mName.C_Str()
			: "animation_" + std::to_string(index);
		record.duration = static_cast<float>(source.mDuration / ticks);
		for (unsigned channel = 0; channel < source.mNumChannels; ++channel) {
			const aiNodeAnim& node = *source.mChannels[channel];
			const std::string target = node.mNodeName.C_Str();
			const auto addVectorTrack = [&](Lotte::Asset::ClipPath path, const aiVectorKey* keys,
											unsigned count) {
				if (keys == nullptr || count == 0)
					return;
				Lotte::Asset::ClipTrack track;
				track.target = target;
				track.path = path;
				track.interpolation = Lotte::Asset::ClipInterpolation::Linear;
				track.keys.reserve(count);
				for (unsigned key = 0; key < count; ++key) {
					Lotte::Asset::ClipKey converted;
					converted.time = static_cast<float>(keys[key].mTime / ticks);
					converted.value = { keys[key].mValue.x, keys[key].mValue.y,
										keys[key].mValue.z, 0.0f };
					track.keys.push_back(converted);
				}
				record.tracks.push_back(std::move(track));
			};
			addVectorTrack(Lotte::Asset::ClipPath::Translation, node.mPositionKeys,
						   node.mNumPositionKeys);
			addVectorTrack(Lotte::Asset::ClipPath::Scale, node.mScalingKeys,
						   node.mNumScalingKeys);
			if (node.mRotationKeys != nullptr && node.mNumRotationKeys != 0) {
				Lotte::Asset::ClipTrack track;
				track.target = target;
				track.path = Lotte::Asset::ClipPath::Rotation;
				track.interpolation = Lotte::Asset::ClipInterpolation::Linear;
				track.keys.reserve(node.mNumRotationKeys);
				for (unsigned key = 0; key < node.mNumRotationKeys; ++key) {
					Lotte::Asset::ClipKey converted;
					converted.time = static_cast<float>(node.mRotationKeys[key].mTime / ticks);
					const aiQuaternion& value = node.mRotationKeys[key].mValue;
					converted.value = { value.x, value.y, value.z, value.w };
					track.keys.push_back(converted);
				}
				record.tracks.push_back(std::move(track));
			}
		}
		if (source.mNumMorphMeshChannels != 0)
			report.lines.push_back("clip '" + record.name
				+ "': morph animation channels were dropped (weights are not sampled)");
		if (record.tracks.empty()) {
			report.lines.push_back("clip '" + record.name + "' has no usable channel; dropped");
			continue;
		}
		clips.push_back(std::move(record));
	}
	return clips;
}

} // namespace

ConvertedRecords assimpRecords(const aiScene& scene,
							   const std::vector<Lotte::Gfx::MeshData>& meshes,
							   const std::vector<glm::mat4>& meshWorlds,
							   ConversionReport& report)
{
	ConvertedRecords records;
	std::vector<AssimpNode> nodes;
	std::unordered_map<std::string, std::uint32_t> byName;
	if (scene.mRootNode != nullptr)
		flattenNodes(*scene.mRootNode, -1, nodes, byName);
	const std::string skeletonName = scene.mRootNode != nullptr && scene.mRootNode->mName.length > 0
		? scene.mRootNode->mName.C_Str() : "skeleton";
	records.skeleton = skeletonOf(scene, nodes, byName, skeletonName, report);
	std::vector<std::string> meshNames;
	meshNames.reserve(meshes.size());
	for (const Lotte::Gfx::MeshData& mesh : meshes)
		meshNames.push_back(mesh.name());
	if (records.skeleton.has_value())
		records.skins = skinsOf(scene, meshNames, records.skeleton->name, report);
	records.morphs = morphsOf(scene, meshes, meshWorlds, report);
	records.clips = clipsOf(scene, report);
	return records;
}
















} // namespace AssetConvert
