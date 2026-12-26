#include <Lotte/GFX/LteWorldDataFormat.hpp>
#include <cmath>
#include <limits>
#include <memory>
#include <stdexcept>

namespace Lotte {
namespace Gfx {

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

bool isFiniteVec3(const glm::vec3& v) noexcept
{
	return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool isFiniteVec2(const glm::vec2& v) noexcept
{
	return std::isfinite(v.x) && std::isfinite(v.y);
}

void writeVec3(Asset::RecordStream& stream, const glm::vec3& v)
{
	stream << v.x << v.y << v.z;
}

bool readVec3(Asset::RecordStream& stream, glm::vec3& v)
{
	if (!hasRemaining(stream.device, 3u * sizeof(float)))
		return false;
	stream >> v.x >> v.y >> v.z;
	return true;
}

bool validateCubemap(const Material::CubemapImage& cube, std::string& reason)
{
	if (!cube.valid() || cube.size == 0u) {
		reason = "embedded cubemap is empty or face sizes disagree";
		return false;
	}
	if (cube.size > SkyShellMaxCubemapSize) {
		reason = "embedded cubemap exceeds maximum permitted face size";
		return false;
	}
	for (std::size_t face = 0; face < 6u; ++face) {
		for (const glm::vec3& texel : cube.faces[face]) {
			if (!isFiniteVec3(texel)) {
				reason = "embedded cubemap contains a non-finite texel";
				return false;
			}
		}
	}
	return true;
}

void writeCubemap(Asset::RecordStream& stream, const Material::CubemapImage& cube)
{
	stream << cube.size;
	for (std::size_t face = 0; face < 6u; ++face) {
		for (const glm::vec3& texel : cube.faces[face])
			writeVec3(stream, texel);
	}
}

Asset::RecordStatus readCubemap(Asset::RecordStream& stream, Material::CubemapImage& cube,
		std::string& message)
{
	if (!hasRemaining(stream.device, sizeof(std::uint32_t))) {
		message = "the stream ended before the embedded cubemap size";
		return Asset::RecordStatus::Truncated;
	}
	std::uint32_t size = 0;
	if (const auto status = Asset::readRecordCount(stream, size, SkyShellMaxCubemapSize,
												   6u * 3u * sizeof(float), "cubemap edge",
												   message);
		status != Asset::RecordStatus::Ok) {
		return status;
	}
	if (size == 0u) {
		message = "embedded cubemap edge size must be non-zero";
		return Asset::RecordStatus::BadLayout;
	}
	const std::uint64_t faceTexels = static_cast<std::uint64_t>(size) * size;
	const std::uint64_t totalBytes = faceTexels * 6u * 3u * sizeof(float);
	if (totalBytes > Asset::RecordPayloadLimit) {
		message = "embedded cubemap exceeds the record payload limit";
		return Asset::RecordStatus::BadLayout;
	}
	if (!hasRemaining(stream.device, static_cast<std::size_t>(totalBytes))) {
		message = "the stream ended inside an embedded cubemap";
		return Asset::RecordStatus::Truncated;
	}
	cube.size = size;
	for (std::size_t face = 0; face < 6u; ++face) {
		cube.faces[face].resize(static_cast<std::size_t>(faceTexels));
		for (glm::vec3& texel : cube.faces[face]) {
			if (!readVec3(stream, texel)) {
				message = "the stream ended inside an embedded cubemap face";
				return Asset::RecordStatus::Truncated;
			}
		}
	}
	if (!validateCubemap(cube, message))
		return Asset::RecordStatus::BadLayout;
	return Asset::RecordStatus::Ok;
}

std::string fogInvalidReason(const FogVolumeScene& scene)
{
	if (!std::isfinite(scene.ambientDensity) || scene.ambientDensity < 0.0f)
		return "fog ambient density must be finite and non-negative";
	if (!isFiniteVec3(scene.ambientScattering))
		return "fog ambient scattering must be finite";
	if (scene.volumes.size() > FogSceneMaxVolumes)
		return "fog scene exceeds maximum permitted volume count";
	for (const FogVolume& volume : scene.volumes) {
		if (!isFiniteVec3(volume.centre) || !isFiniteVec3(volume.halfExtent)
			|| !isFiniteVec3(volume.scattering))
			return "a fog volume contains a non-finite vector";
		if (!std::isfinite(volume.density) || !std::isfinite(volume.falloff))
			return "a fog volume contains a non-finite scalar";
	}
	return {};
}

std::string skyInvalidReason(const SkyShellRecord& record)
{
	const SkyShell& s = record.shell;
	if (!std::isfinite(s.outer) || !std::isfinite(s.cloudHeight)
		|| !std::isfinite(s.inner) || !std::isfinite(s.cloudOpacity)
		|| !isFiniteVec2(s.cloudScroll)) {
		return "sky shell parameters must be finite";
	}
	if (s.outer <= s.inner)
		return "sky shell outer radius must exceed inner radius";
	std::string reason;
	if (record.embeddedSky.has_value() && !validateCubemap(*record.embeddedSky, reason))
		return "outer " + reason;
	if (record.embeddedClouds.has_value() && !validateCubemap(*record.embeddedClouds, reason))
		return "cloud " + reason;
	return {};
}

} // namespace

Asset::RecordWriteResult writeProbeGrid(Elv::Io::Device& device,
		const Material::IrradianceProbeGrid& grid)
{
	Asset::RecordWriteResult result;
	if (!device.isValid()) {
		result.status = Asset::RecordStatus::DeviceError;
		result.message = "the device is not open";
		return result;
	}
	if (!grid.isValid()) {
		result.status = Asset::RecordStatus::BadLayout;
		result.message = "the irradiance probe grid is invalid";
		return result;
	}
	if (grid.probeCount() > ProbeGridMaxProbes) {
		result.status = Asset::RecordStatus::BadLayout;
		result.message = "the irradiance probe grid exceeds ProbeGridMaxProbes";
		return result;
	}
	if (!isFiniteVec3(grid.fallback())) {
		result.status = Asset::RecordStatus::BadLayout;
		result.message = "the irradiance probe grid fallback is not finite";
		return result;
	}
	Asset::RecordStream stream(device);
	Asset::writeRecordHeader(stream, ProbeGridFileMagic, ProbeGridFileMajor, ProbeGridFileMinor);
	writeVec3(stream, grid.minimum());
	writeVec3(stream, grid.maximum());
	writeVec3(stream, grid.fallback());
	const glm::uvec3 counts = grid.counts();
	stream << counts.x << counts.y << counts.z << static_cast<std::uint32_t>(grid.probeCount());
	for (std::uint32_t z = 0; z < counts.z; ++z) {
		for (std::uint32_t y = 0; y < counts.y; ++y) {
			for (std::uint32_t x = 0; x < counts.x; ++x) {
				const Material::ShIrradiance sh = grid.probeSh(glm::uvec3(x, y, z));
				for (const glm::vec3& coeff : sh.coefficients)
					writeVec3(stream, coeff);
			}
		}
	}
	if (!device.flush()) {
		result.status = Asset::RecordStatus::DeviceError;
		result.message = "the device refused the flush";
	}
	return result;
}

ProbeGridReadResult readProbeGrid(Elv::Io::Device& device)
{
	ProbeGridReadResult result;
	const auto fail = [&result](Asset::RecordStatus status, std::string message) {
		result.status = status;
		result.message = std::move(message);
		result.grid.reset();
		return result;
	};
	if (!device.isValid())
		return fail(Asset::RecordStatus::DeviceError, "the device is not open");

	Asset::RecordStream stream(device);
	Asset::RecordHeader header;
	std::string message;
	if (const auto status = Asset::readRecordHeader(stream, ProbeGridFileMagic,
													ProbeGridFileMajor, header, message);
		status != Asset::RecordStatus::Ok)
		return fail(status, std::move(message));

	glm::vec3 minimum { 0.0f };
	glm::vec3 maximum { 0.0f };
	glm::vec3 fallback { 0.0f };
	if (!readVec3(stream, minimum) || !readVec3(stream, maximum) || !readVec3(stream, fallback))
		return fail(Asset::RecordStatus::Truncated, "the stream ended inside probe grid bounds");
	if (!hasRemaining(device, 4u * sizeof(std::uint32_t)))
		return fail(Asset::RecordStatus::Truncated, "the stream ended inside probe grid counts");
	glm::uvec3 counts { 0u };
	std::uint32_t probeCount = 0;
	stream >> counts.x >> counts.y >> counts.z >> probeCount;
	if (counts.x == 0u || counts.y == 0u || counts.z == 0u)
		return fail(Asset::RecordStatus::BadLayout, "probe grid counts must be non-zero");
	const std::uint64_t expectedCount =
		static_cast<std::uint64_t>(counts.x) * counts.y * counts.z;
	if (expectedCount != probeCount || probeCount > ProbeGridMaxProbes)
		return fail(Asset::RecordStatus::BadLayout, "probe grid count disagrees with dimensions");
	const std::uint64_t shBytes = static_cast<std::uint64_t>(probeCount)
		* Material::ShIrradianceCoefficients * 3u * sizeof(float);
	if (shBytes > Asset::RecordPayloadLimit)
		return fail(Asset::RecordStatus::BadLayout, "probe grid payload exceeds limit");
	if (!hasRemaining(device, static_cast<std::size_t>(shBytes)))
		return fail(Asset::RecordStatus::Truncated, "the stream ended inside probe SH coefficients");
	if (!isFiniteVec3(minimum) || !isFiniteVec3(maximum) || !isFiniteVec3(fallback)
		|| !glm::all(glm::lessThanEqual(minimum, maximum))) {
		return fail(Asset::RecordStatus::BadLayout, "probe grid bounds or fallback are invalid");
	}

	Material::IrradianceProbeGrid grid(minimum, maximum, counts, fallback);
	for (std::uint32_t z = 0; z < counts.z; ++z) {
		for (std::uint32_t y = 0; y < counts.y; ++y) {
			for (std::uint32_t x = 0; x < counts.x; ++x) {
				Material::ShIrradiance sh;
				for (glm::vec3& coeff : sh.coefficients) {
					if (!readVec3(stream, coeff) || !isFiniteVec3(coeff)) {
						return fail(Asset::RecordStatus::BadLayout,
							"invalid SH coefficient in probe grid");
					}
				}
				(void)grid.setProbeSh(glm::uvec3(x, y, z), sh);
			}
		}
	}
	result.grid = std::move(grid);
	return result;
}

std::vector<glm::fvec4> packProbeGridGpuData(const Material::IrradianceProbeGrid& grid)
{
	if (!grid.isValid())
		return {};
	const glm::uvec3 counts = grid.counts();
	std::vector<glm::fvec4> packed;
	packed.reserve(grid.probeCount() * Material::ShProbeFloat4s);
	for (std::uint32_t z = 0; z < counts.z; ++z) {
		for (std::uint32_t y = 0; y < counts.y; ++y) {
			for (std::uint32_t x = 0; x < counts.x; ++x) {
				const Material::ShIrradiance sh = grid.probeSh(glm::uvec3(x, y, z));
				for (std::size_t c = 0; c < Material::ShIrradianceCoefficients; ++c)
					packed.emplace_back(sh.coefficients[c], 0.0f);
			}
		}
	}
	return packed;
}

Buffer uploadProbeGridBuffer(ResourceFactory& factory, const Material::IrradianceProbeGrid& grid,
		std::uint32_t maxProbes)
{
	if (!grid.isValid())
		throw std::invalid_argument("uploadProbeGridBuffer: probe grid is invalid");
	if (maxProbes == 0u || grid.probeCount() > maxProbes)
		throw std::invalid_argument("uploadProbeGridBuffer: probe grid exceeds maxProbes");
	auto data = std::make_shared<std::vector<glm::fvec4> >(packProbeGridGpuData(grid));
	const std::uint64_t bytes = static_cast<std::uint64_t>(data->size()) * sizeof(glm::fvec4);
	if (bytes > std::numeric_limits<std::uint32_t>::max())
		throw std::invalid_argument("uploadProbeGridBuffer: payload exceeds 32-bit buffer size");
	return factory.createBuffer(static_cast<std::uint32_t>(bytes), Kld::BUFFER_USAGE_STORAGE,
		data->data(), data);
}

Asset::RecordWriteResult writeFogVolumeScene(Elv::Io::Device& device, const FogVolumeScene& scene)
{
	Asset::RecordWriteResult result;
	if (!device.isValid()) {
		result.status = Asset::RecordStatus::DeviceError;
		result.message = "the device is not open";
		return result;
	}
	if (std::string reason = fogInvalidReason(scene); !reason.empty()) {
		result.status = Asset::RecordStatus::BadLayout;
		result.message = std::move(reason);
		return result;
	}
	Asset::RecordStream stream(device);
	Asset::writeRecordHeader(stream, FogSceneFileMagic, FogSceneFileMajor, FogSceneFileMinor);
	stream << scene.ambientDensity;
	writeVec3(stream, scene.ambientScattering);
	stream << static_cast<std::uint32_t>(scene.volumes.size());
	for (const FogVolume& volume : scene.volumes) {
		writeVec3(stream, volume.centre);
		writeVec3(stream, volume.halfExtent);
		stream << volume.density << volume.falloff;
		writeVec3(stream, volume.scattering);
	}
	if (!device.flush()) {
		result.status = Asset::RecordStatus::DeviceError;
		result.message = "the device refused the flush";
	}
	return result;
}

FogSceneReadResult readFogVolumeScene(Elv::Io::Device& device)
{
	FogSceneReadResult result;
	const auto fail = [&result](Asset::RecordStatus status, std::string message) {
		result.status = status;
		result.message = std::move(message);
		result.scene.reset();
		return result;
	};
	if (!device.isValid())
		return fail(Asset::RecordStatus::DeviceError, "the device is not open");

	Asset::RecordStream stream(device);
	Asset::RecordHeader header;
	std::string message;
	if (const auto status = Asset::readRecordHeader(stream, FogSceneFileMagic,
													FogSceneFileMajor, header, message);
		status != Asset::RecordStatus::Ok)
		return fail(status, std::move(message));

	if (!hasRemaining(device, sizeof(float) * 4u + sizeof(std::uint32_t)))
		return fail(Asset::RecordStatus::Truncated, "the stream ended inside fog scene header");
	FogVolumeScene scene;
	stream >> scene.ambientDensity;
	if (!readVec3(stream, scene.ambientScattering))
		return fail(Asset::RecordStatus::Truncated, "the stream ended inside fog ambient colour");
	std::uint32_t volumeCount = 0;
	constexpr std::size_t kVolumeBytes = 11u * sizeof(float);
	if (const auto status = Asset::readRecordCount(stream, volumeCount, FogSceneMaxVolumes,
												   kVolumeBytes, "fog volumes", message);
		status != Asset::RecordStatus::Ok)
		return fail(status, std::move(message));
	if (!hasRemaining(device, static_cast<std::size_t>(volumeCount) * kVolumeBytes))
		return fail(Asset::RecordStatus::Truncated, "the stream ended inside fog volumes");
	scene.volumes.reserve(volumeCount);
	for (std::uint32_t i = 0; i < volumeCount; ++i) {
		FogVolume volume;
		if (!readVec3(stream, volume.centre) || !readVec3(stream, volume.halfExtent))
			return fail(Asset::RecordStatus::Truncated, "the stream ended inside a fog volume");
		stream >> volume.density >> volume.falloff;
		if (!readVec3(stream, volume.scattering))
			return fail(Asset::RecordStatus::Truncated, "the stream ended inside fog scattering");
		scene.volumes.push_back(volume);
	}
	if (std::string reason = fogInvalidReason(scene); !reason.empty())
		return fail(Asset::RecordStatus::BadLayout, std::move(reason));
	result.scene = std::move(scene);
	return result;
}

std::vector<glm::fvec4> packFroxelVolumeGpuData(const FroxelVolume& volume)
{
	if (volume.width == 0u || volume.height == 0u || volume.depth == 0u)
		return {};
	const std::size_t cells =
		static_cast<std::size_t>(volume.width) * volume.height * volume.depth;
	if (volume.transmittance.size() < cells || volume.inscatter.size() < cells)
		return {};
	std::vector<glm::fvec4> packed;
	packed.reserve(cells);
	for (std::size_t i = 0; i < cells; ++i)
		packed.emplace_back(volume.inscatter[i], volume.transmittance[i]);
	return packed;
}

Texture uploadFroxelVolumeTexture(ResourceFactory& factory, const FroxelVolume& volume,
		std::uint32_t usage)
{
	if (volume.width == 0u || volume.height == 0u || volume.depth == 0u)
		throw std::invalid_argument("uploadFroxelVolumeTexture: volume is empty");
	if (volume.width > 65535u || volume.height > 65535u || volume.depth > 65535u)
		throw std::invalid_argument("uploadFroxelVolumeTexture: volume exceeds 16-bit extents");
	auto data = std::make_shared<std::vector<glm::fvec4> >(packFroxelVolumeGpuData(volume));
	if (data->empty())
		throw std::invalid_argument("uploadFroxelVolumeTexture: volume payload is incomplete");
	factory.retain(data);
	return factory.createTexture3D(Kld::TextureFormat::RGBA32F,
		static_cast<std::uint16_t>(volume.width),
		static_cast<std::uint16_t>(volume.height),
		static_cast<std::uint16_t>(volume.depth),
		data->data(), {}, usage);
}

Texture bakeAndUploadFogVolume(ResourceFactory& factory, const FogVolumeScene& scene,
		const glm::vec3& minimum, const glm::vec3& maximum, glm::uvec3 counts,
		std::uint32_t usage)
{
	const FroxelVolume baked = bakeFogVolume(scene, minimum, maximum, counts);
	return uploadFroxelVolumeTexture(factory, baked, usage);
}

Asset::RecordWriteResult writeSkyShell(Elv::Io::Device& device, const SkyShellRecord& record)
{
	Asset::RecordWriteResult result;
	if (!device.isValid()) {
		result.status = Asset::RecordStatus::DeviceError;
		result.message = "the device is not open";
		return result;
	}
	if (std::string reason = skyInvalidReason(record); !reason.empty()) {
		result.status = Asset::RecordStatus::BadLayout;
		result.message = std::move(reason);
		return result;
	}
	Asset::RecordStream stream(device);
	Asset::writeRecordHeader(stream, SkyShellFileMagic, SkyShellFileMajor, SkyShellFileMinor);
	stream << record.shell.outer << record.shell.cloudHeight << record.shell.inner
		   << record.shell.cloudScroll.x << record.shell.cloudScroll.y << record.shell.cloudOpacity;
	if (!Asset::writeRecordString(stream, record.skyCubemap)
		|| !Asset::writeRecordString(stream, record.cloudCubemap)) {
		result.status = Asset::RecordStatus::BadLayout;
		result.message = "a sky shell cubemap path exceeds the record string limit";
		return result;
	}
	const std::uint8_t hasSky = record.embeddedSky.has_value() ? 1u : 0u;
	stream << hasSky;
	if (record.embeddedSky.has_value())
		writeCubemap(stream, *record.embeddedSky);
	const std::uint8_t hasClouds = record.embeddedClouds.has_value() ? 1u : 0u;
	stream << hasClouds;
	if (record.embeddedClouds.has_value())
		writeCubemap(stream, *record.embeddedClouds);
	if (!device.flush()) {
		result.status = Asset::RecordStatus::DeviceError;
		result.message = "the device refused the flush";
	}
	return result;
}

SkyShellReadResult readSkyShell(Elv::Io::Device& device)
{
	SkyShellReadResult result;
	const auto fail = [&result](Asset::RecordStatus status, std::string message) {
		result.status = status;
		result.message = std::move(message);
		result.record.reset();
		return result;
	};
	if (!device.isValid())
		return fail(Asset::RecordStatus::DeviceError, "the device is not open");

	Asset::RecordStream stream(device);
	Asset::RecordHeader header;
	std::string message;
	if (const auto status = Asset::readRecordHeader(stream, SkyShellFileMagic,
													SkyShellFileMajor, header, message);
		status != Asset::RecordStatus::Ok)
		return fail(status, std::move(message));

	if (!hasRemaining(device, 6u * sizeof(float)))
		return fail(Asset::RecordStatus::Truncated, "the stream ended inside sky shell header");
	SkyShellRecord record;
	stream >> record.shell.outer >> record.shell.cloudHeight >> record.shell.inner
		   >> record.shell.cloudScroll.x >> record.shell.cloudScroll.y >> record.shell.cloudOpacity;
	if (const auto status = Asset::readRecordString(stream, record.skyCubemap, message);
		status != Asset::RecordStatus::Ok)
		return fail(status, std::move(message));
	if (const auto status = Asset::readRecordString(stream, record.cloudCubemap, message);
		status != Asset::RecordStatus::Ok)
		return fail(status, std::move(message));

	if (!hasRemaining(device, sizeof(std::uint8_t)))
		return fail(Asset::RecordStatus::Truncated, "the stream ended before embedded sky flag");
	std::uint8_t hasSky = 0;
	stream >> hasSky;
	if (hasSky > 1u)
		return fail(Asset::RecordStatus::BadLayout, "invalid embedded sky flag");
	if (hasSky == 1u) {
		Material::CubemapImage cube;
		if (const auto status = readCubemap(stream, cube, message);
			status != Asset::RecordStatus::Ok)
			return fail(status, std::move(message));
		record.embeddedSky = std::move(cube);
	}

	if (!hasRemaining(device, sizeof(std::uint8_t)))
		return fail(Asset::RecordStatus::Truncated, "the stream ended before embedded cloud flag");
	std::uint8_t hasClouds = 0;
	stream >> hasClouds;
	if (hasClouds > 1u)
		return fail(Asset::RecordStatus::BadLayout, "invalid embedded cloud flag");
	if (hasClouds == 1u) {
		Material::CubemapImage cube;
		if (const auto status = readCubemap(stream, cube, message);
			status != Asset::RecordStatus::Ok)
			return fail(status, std::move(message));
		record.embeddedClouds = std::move(cube);
	}

	if (std::string reason = skyInvalidReason(record); !reason.empty())
		return fail(Asset::RecordStatus::BadLayout, std::move(reason));
	result.record = std::move(record);
	return result;
}

std::vector<glm::fvec4> packCubemapGpuData(const Material::CubemapImage& cube)
{
	if (!cube.valid() || cube.size == 0u)
		return {};
	const std::size_t faceTexels = static_cast<std::size_t>(cube.size) * cube.size;
	std::vector<glm::fvec4> packed;
	packed.reserve(faceTexels * 6u);
	for (std::size_t face = 0; face < 6u; ++face) {
		for (const glm::vec3& texel : cube.faces[face])
			packed.emplace_back(texel, 1.0f);
	}
	return packed;
}

Texture uploadCubemapTextureArray(ResourceFactory& factory, const Material::CubemapImage& cube,
		std::uint32_t usage)
{
	if (!cube.valid() || cube.size == 0u)
		throw std::invalid_argument("uploadCubemapTextureArray: cubemap is invalid");
	if (cube.size > 65535u)
		throw std::invalid_argument("uploadCubemapTextureArray: cubemap exceeds 16-bit extent");
	auto data = std::make_shared<std::vector<glm::fvec4> >(packCubemapGpuData(cube));
	factory.retain(data);
	return factory.createTexture2DArray(Kld::TextureFormat::RGBA32F,
		static_cast<std::uint16_t>(cube.size),
		static_cast<std::uint16_t>(cube.size),
		6u, data->data(), {}, usage);
}

} // namespace Gfx
} // namespace Lotte
