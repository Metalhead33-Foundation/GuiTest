#include <Lotte/Asset/LteModelFormat.hpp>
#include <Lotte/GFX/LteMeshFormat.hpp>
#include <cmath>
#include <unordered_set>

namespace Lotte {
namespace Asset {

namespace {

bool hasRemaining(Elv::Io::Device& device, std::size_t needed) noexcept
{
	const long pos = device.tell();
	const std::size_t total = device.size();
	if (pos < 0)
		return false;
	const std::size_t offset = static_cast<std::size_t>(pos);
	return total >= offset && (total - offset) >= needed;
}

std::string invalidReason(const ModelRecord& record)
{
	if (record.name.empty())
		return "the model has no name";
	if (!std::isfinite(record.shadowBias) || record.shadowBias < 0.0f)
		return "the model shadow bias must be finite and non-negative";
	if (record.lods.empty())
		return "the model must declare at least one LOD entry";
	if (record.lods.size() > ModelLodLimit)
		return "the model declares more LOD entries than allowed";
	for (std::size_t i = 0; i < record.lods.size(); ++i) {
		const ModelLodEntry& lod = record.lods[i];
		if (lod.mesh.empty())
			return "a model LOD entry has an empty mesh path";
		if (!std::isfinite(lod.minScreenError) || lod.minScreenError < 0.0f)
			return "a model LOD minScreenError must be finite and non-negative";
		if (!std::isfinite(lod.shadowBiasScale) || lod.shadowBiasScale <= 0.0f)
			return "a model LOD shadowBiasScale must be finite and positive";
		if (i > 0u && i + 1u <= record.lods.size()) {
			const float previous = record.lods[i - 1u].minScreenError;
			if (i + 1u < record.lods.size() && lod.minScreenError > previous)
				return "model LOD minScreenError thresholds must be non-increasing";
		}
	}
	if (record.materials.size() > ModelMaterialLimit)
		return "the model declares more material bindings than allowed";
	std::unordered_set<std::uint32_t> slots;
	slots.reserve(record.materials.size());
	for (const ModelMaterialBinding& binding : record.materials) {
		if (binding.material.empty())
			return "a model material binding has an empty material path";
		if (!slots.insert(binding.slot).second)
			return "two model material bindings share slot " + std::to_string(binding.slot);
	}
	if (record.defaultClips.size() > ModelClipLimit)
		return "the model declares more default clips than allowed";
	for (const std::string& clip : record.defaultClips) {
		if (clip.empty())
			return "a model default clip path is empty";
	}
	return {};
}

} // namespace

Lotte::Gfx::LodChain ModelRecord::toLodChain() const
{
	Lotte::Gfx::LodChain chain;
	chain.shadowBias = shadowBias;
	if (lods.size() > 1u) {
		chain.thresholds.reserve(lods.size() - 1u);
		for (std::size_t i = 0; i + 1u < lods.size(); ++i)
			chain.thresholds.push_back(lods[i].minScreenError);
	}
	return chain;
}

const ModelMaterialBinding* ModelRecord::findMaterialBinding(std::uint32_t slot) const noexcept
{
	for (const ModelMaterialBinding& binding : materials) {
		if (binding.slot == slot)
			return &binding;
	}
	return nullptr;
}

RecordWriteResult writeModelRecord(Elv::Io::Device& device, const ModelRecord& record)
{
	RecordWriteResult result;
	if (!device.isValid()) {
		result.status = RecordStatus::DeviceError;
		result.message = "the device is not open";
		return result;
	}
	if (std::string reason = invalidReason(record); !reason.empty()) {
		result.status = RecordStatus::BadLayout;
		result.message = std::move(reason);
		return result;
	}
	RecordStream stream(device);
	writeRecordHeader(stream, ModelFileMagic, ModelFileMajor, ModelFileMinor);
	if (!writeRecordString(stream, record.name)
		|| !writeRecordString(stream, record.skeleton)
		|| !writeRecordString(stream, record.skin)
		|| !writeRecordString(stream, record.morph)) {
		result.status = RecordStatus::BadLayout;
		result.message = "a model header string exceeds the record string limit";
		return result;
	}
	stream << record.shadowBias;
	stream << static_cast<std::uint32_t>(record.lods.size());
	for (const ModelLodEntry& lod : record.lods) {
		if (!writeRecordString(stream, lod.mesh)) {
			result.status = RecordStatus::BadLayout;
			result.message = "a model LOD mesh path exceeds the record string limit";
			return result;
		}
		stream << lod.minScreenError << lod.shadowBiasScale;
	}
	stream << static_cast<std::uint32_t>(record.materials.size());
	for (const ModelMaterialBinding& binding : record.materials) {
		stream << binding.slot;
		if (!writeRecordString(stream, binding.material)
			|| !writeRecordString(stream, binding.materialName)) {
			result.status = RecordStatus::BadLayout;
			result.message = "a model material binding string exceeds the record string limit";
			return result;
		}
	}
	stream << static_cast<std::uint32_t>(record.defaultClips.size());
	for (const std::string& clip : record.defaultClips) {
		if (!writeRecordString(stream, clip)) {
			result.status = RecordStatus::BadLayout;
			result.message = "a model clip path exceeds the record string limit";
			return result;
		}
	}
	if (!writeRecordString(stream, record.viseme)
		|| !writeRecordString(stream, record.visemeMap)) {
		result.status = RecordStatus::BadLayout;
		result.message = "a model viseme string exceeds the record string limit";
		return result;
	}
	if (!device.flush()) {
		result.status = RecordStatus::DeviceError;
		result.message = "the device refused the flush";
	}
	return result;
}

ModelReadResult readModelRecord(Elv::Io::Device& device)
{
	ModelReadResult result;
	const auto fail = [&result](RecordStatus status, std::string message) {
		result.status = status;
		result.message = std::move(message);
		result.record.reset();
		return result;
	};
	if (!device.isValid())
		return fail(RecordStatus::DeviceError, "the device is not open");

	RecordStream stream(device);
	RecordHeader header;
	std::string message;
	if (const RecordStatus status = readRecordHeader(stream, ModelFileMagic, ModelFileMajor, header,
													 message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));

	ModelRecord record;
	if (const RecordStatus status = readRecordString(stream, record.name, message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));
	if (const RecordStatus status = readRecordString(stream, record.skeleton, message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));
	if (const RecordStatus status = readRecordString(stream, record.skin, message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));
	if (const RecordStatus status = readRecordString(stream, record.morph, message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));

	if (!hasRemaining(device, sizeof(float) + sizeof(std::uint32_t)))
		return fail(RecordStatus::Truncated, "the stream ended before the model LOD table");
	stream >> record.shadowBias;

	std::uint32_t lodCount = 0;
	if (const RecordStatus status = readRecordCount(stream, lodCount, ModelLodLimit,
													sizeof(std::uint32_t) + 2u * sizeof(float),
													"LOD entries", message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));
	record.lods.reserve(lodCount);
	for (std::uint32_t i = 0; i < lodCount; ++i) {
		ModelLodEntry lod;
		if (const RecordStatus status = readRecordString(stream, lod.mesh, message);
			status != RecordStatus::Ok)
			return fail(status, std::move(message));
		if (!hasRemaining(device, 2u * sizeof(float)))
			return fail(RecordStatus::Truncated, "the stream ended inside a model LOD entry");
		stream >> lod.minScreenError >> lod.shadowBiasScale;
		record.lods.push_back(std::move(lod));
	}

	if (!hasRemaining(device, sizeof(std::uint32_t)))
		return fail(RecordStatus::Truncated, "the stream ended before the material binding count");
	std::uint32_t materialCount = 0;
	if (const RecordStatus status = readRecordCount(stream, materialCount, ModelMaterialLimit,
													sizeof(std::uint32_t) + 2u * sizeof(std::uint32_t),
													"material bindings", message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));
	record.materials.reserve(materialCount);
	for (std::uint32_t i = 0; i < materialCount; ++i) {
		ModelMaterialBinding binding;
		if (!hasRemaining(device, sizeof(std::uint32_t)))
			return fail(RecordStatus::Truncated, "the stream ended inside a material binding");
		stream >> binding.slot;
		if (const RecordStatus status = readRecordString(stream, binding.material, message);
			status != RecordStatus::Ok)
			return fail(status, std::move(message));
		if (const RecordStatus status = readRecordString(stream, binding.materialName, message);
			status != RecordStatus::Ok)
			return fail(status, std::move(message));
		record.materials.push_back(std::move(binding));
	}

	if (!hasRemaining(device, sizeof(std::uint32_t)))
		return fail(RecordStatus::Truncated, "the stream ended before the default clip count");
	std::uint32_t clipCount = 0;
	if (const RecordStatus status = readRecordCount(stream, clipCount, ModelClipLimit,
													sizeof(std::uint32_t), "default clips",
													message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));
	record.defaultClips.reserve(clipCount);
	for (std::uint32_t i = 0; i < clipCount; ++i) {
		std::string clip;
		if (const RecordStatus status = readRecordString(stream, clip, message);
			status != RecordStatus::Ok)
			return fail(status, std::move(message));
		record.defaultClips.push_back(std::move(clip));
	}

	if (const RecordStatus status = readRecordString(stream, record.viseme, message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));
	if (const RecordStatus status = readRecordString(stream, record.visemeMap, message);
		status != RecordStatus::Ok)
		return fail(status, std::move(message));

	if (std::string reason = invalidReason(record); !reason.empty())
		return fail(RecordStatus::BadLayout, std::move(reason));
	result.record = std::move(record);
	return result;
}

std::optional<Lotte::Gfx::LodMeshChain> loadModelLodMeshChain(
		const ModelRecord& record,
		const std::function<std::unique_ptr<Elv::Io::Device>(std::string_view)>& openDevice,
		std::string* errorOut)
{
	const auto fail = [errorOut](const std::string& reason) -> std::optional<Lotte::Gfx::LodMeshChain> {
		if (errorOut)
			*errorOut = reason;
		return std::nullopt;
	};
	if (std::string reason = invalidReason(record); !reason.empty())
		return fail(reason);
	if (!openDevice)
		return fail("loadModelLodMeshChain: openDevice callback is empty");

	Lotte::Gfx::LodMeshChain chain(record.toLodChain());
	for (const ModelLodEntry& lod : record.lods) {
		std::unique_ptr<Elv::Io::Device> device = openDevice(lod.mesh);
		if (!device || !device->isValid())
			return fail("failed to open LOD mesh '" + lod.mesh + "'");
		Lotte::Gfx::MeshReadResult read = Lotte::Gfx::readMesh(*device);
		if (!read.ok() || !read.mesh.has_value())
			return fail("failed to read LOD mesh '" + lod.mesh + "': " + read.message);
		chain.addLevel(std::move(*read.mesh));
	}
	return chain;
}

} // namespace Asset
} // namespace Lotte
