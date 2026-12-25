/**
 * @file LteBuildMap.cpp
 * @brief Clean-room Build Engine `.MAP` v7 binary parser and slope evaluator.
 */
#include <Build/LteBuildMap.hpp>
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>
#include <cmath>

namespace Lotte {
namespace Build {
namespace {

using MapStream = Elv::Io::DataStream<Elv::Util::Endian::Little>;

constexpr std::uint32_t kBuildMapVersion = 7u;
constexpr std::size_t kHeaderBytes = 22u;
constexpr std::size_t kSectorBytes = 40u;
constexpr std::size_t kWallBytes = 32u;
constexpr std::size_t kSpriteBytes = 44u;

} // namespace

float BuildMap::heightAt(std::size_t sectorIndex, bool ceiling, float px, float py) const noexcept
{
	if (sectorIndex >= sectors.size())
		return 0.0f;
	const BuildSector& sec = sectors[sectorIndex];
	const float baseZ = static_cast<float>(ceiling ? sec.ceilingZ : sec.floorZ);
	const std::uint16_t stat = ceiling ? sec.ceilingStat : sec.floorStat;
	const std::int16_t heinum = ceiling ? sec.ceilingHeinum : sec.floorHeinum;
	if ((stat & BuildSector::kStatSloped) == 0u || heinum == 0)
		return baseZ;
	if (sec.wallPtr < 0 || static_cast<std::size_t>(sec.wallPtr) >= walls.size())
		return baseZ;
	const BuildWall& w0 = walls[static_cast<std::size_t>(sec.wallPtr)];
	if (w0.point2 < 0 || static_cast<std::size_t>(w0.point2) >= walls.size())
		return baseZ;
	const BuildWall& w1 = walls[static_cast<std::size_t>(w0.point2)];
	const float dx = static_cast<float>(w1.x - w0.x);
	const float dy = static_cast<float>(w1.y - w0.y);
	const float len = std::hypot(dx, dy);
	if (len <= 1e-4f)
		return baseZ;
	// Signed perpendicular distance into the sector from its first wall.
	const float perp = (dx * (py - static_cast<float>(w0.y)) - dy * (px - static_cast<float>(w0.x))) / len;
	// `heinum` is `tan(angle) * 4096` and Build Z is 16x XY resolution -> deltaZ = heinum * perp / 256.
	return baseZ + (static_cast<float>(heinum) * perp) / 256.0f;
}

BuildMap BuildMap::parse(std::span<const std::byte> bytes, std::string_view nameFallback)
{
	BuildMap map;
	map.name = std::string(nameFallback);
	if (bytes.size() < kHeaderBytes) {
		map.error = "Build MAP is shorter than its 22-byte header";
		return map;
	}
	Euph::Io::ConstBufferDevice device(bytes);
	MapStream stream(device);

	std::uint16_t numSectors = 0;
	stream >> map.version >> map.startX >> map.startY >> map.startZ >> map.startAngle
		   >> map.startSector >> numSectors;

	if (map.version != kBuildMapVersion) {
		map.error = "unsupported Build MAP version " + std::to_string(map.version) + " (expected 7)";
		return map;
	}
	const std::size_t sectorsEnd = kHeaderBytes + std::size_t(numSectors) * kSectorBytes;
	if (sectorsEnd + 2u > bytes.size()) {
		map.error = "Build MAP sector table runs past the end of the file";
		return map;
	}

	map.sectors.resize(numSectors);
	for (std::uint16_t i = 0; i < numSectors; ++i) {
		BuildSector& s = map.sectors[i];
		std::uint8_t filler = 0;
		stream >> s.wallPtr >> s.wallNum >> s.ceilingZ >> s.floorZ
			   >> s.ceilingStat >> s.floorStat
			   >> s.ceilingPicnum >> s.ceilingHeinum
			   >> s.ceilingShade >> s.ceilingPal >> s.ceilingXPanning >> s.ceilingYPanning
			   >> s.floorPicnum >> s.floorHeinum
			   >> s.floorShade >> s.floorPal >> s.floorXPanning >> s.floorYPanning
			   >> s.visibility >> filler >> s.loTag >> s.hiTag >> s.extra;
	}

	std::uint16_t numWalls = 0;
	stream >> numWalls;
	const std::size_t wallsEnd = sectorsEnd + 2u + std::size_t(numWalls) * kWallBytes;
	if (wallsEnd + 2u > bytes.size()) {
		map.error = "Build MAP wall table runs past the end of the file";
		return map;
	}

	map.walls.resize(numWalls);
	for (std::uint16_t i = 0; i < numWalls; ++i) {
		BuildWall& w = map.walls[i];
		stream >> w.x >> w.y >> w.point2 >> w.nextWall >> w.nextSector >> w.cstat
			   >> w.picnum >> w.overPicnum >> w.shade >> w.pal
			   >> w.xRepeat >> w.yRepeat >> w.xPanning >> w.yPanning
			   >> w.loTag >> w.hiTag >> w.extra;
	}

	stream >> map.spriteCount;
	const std::size_t spritesEnd = wallsEnd + 2u + std::size_t(map.spriteCount) * kSpriteBytes;
	if (spritesEnd > bytes.size()) {
		map.error = "Build MAP sprite table runs past the end of the file";
		return map;
	}

	// Validate sector wall ranges and wall point2 links.
	for (std::size_t i = 0; i < map.sectors.size(); ++i) {
		const BuildSector& s = map.sectors[i];
		if (s.wallPtr < 0 || s.wallNum < 0 ||
			std::size_t(s.wallPtr) + std::size_t(s.wallNum) > map.walls.size()) {
			map.error = "Build MAP sector " + std::to_string(i) + " has out-of-range wall slice";
			return map;
		}
	}
	for (std::size_t i = 0; i < map.walls.size(); ++i) {
		const BuildWall& w = map.walls[i];
		if (w.point2 < 0 || static_cast<std::size_t>(w.point2) >= map.walls.size()) {
			map.error = "Build MAP wall " + std::to_string(i) + " has invalid point2";
			return map;
		}
		if (w.nextSector >= 0 && static_cast<std::size_t>(w.nextSector) >= map.sectors.size()) {
			map.error = "Build MAP wall " + std::to_string(i) + " has invalid nextSector";
			return map;
		}
	}
	return map;
}

} // namespace Build
} // namespace Lotte
