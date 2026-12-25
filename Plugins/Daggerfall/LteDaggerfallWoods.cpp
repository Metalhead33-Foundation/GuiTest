/**
 * @file LteDaggerfallWoods.cpp
 * @brief Clean-room streaming reader for Daggerfall's `WOODS.WLD` heightmap world.
 */
#include <Daggerfall/LteDaggerfallWoods.hpp>
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>
#include <algorithm>

namespace Lotte {
namespace Daggerfall {
namespace {

using WoodsStream = Elv::Io::DataStream<Elv::Util::Endian::Little>;

constexpr std::size_t kWoodsHeaderBytes = 144u;
constexpr std::size_t kDataBlockHeaderBytes = 22u;
constexpr std::size_t kDetailGridBytes = 25u;

} // namespace

bool WoodsReader::open(Elv::Io::Device& device, std::uint64_t totalSize)
{
	valid_ = false;
	error_.clear();
	macroMap_.clear();
	width_ = 0;
	height_ = 0;
	totalSize_ = totalSize;

	if (totalSize < kWoodsHeaderBytes) {
		error_ = "WOODS.WLD is shorter than its 144-byte header";
		return false;
	}
	device.seek(0, Elv::Io::SeekOrigin::SET);
	WoodsStream stream(device);

	std::uint32_t offsetSize = 0;
	std::uint32_t w = 0;
	std::uint32_t h = 0;
	std::uint32_t null1 = 0;
	std::uint32_t dataSection1 = 0;
	std::uint32_t unk1 = 0;
	std::uint32_t unk2 = 0;
	std::uint32_t heightMapOffset = 0;
	stream >> offsetSize >> w >> h >> null1 >> dataSection1 >> unk1 >> unk2 >> heightMapOffset;
	(void)null1; (void)dataSection1; (void)unk1; (void)unk2;

	if (w == 0u || h == 0u || w > 4096u || h > 4096u) {
		error_ = "WOODS.WLD dimensions are out of range";
		return false;
	}
	const std::uint64_t cellCount = std::uint64_t(w) * h;
	if (offsetSize < cellCount * 4u || kWoodsHeaderBytes + cellCount * 4u > totalSize) {
		error_ = "WOODS.WLD offset table runs past end of file";
		return false;
	}

	width_ = w;
	height_ = h;
	offsetTableStart_ = static_cast<std::uint32_t>(kWoodsHeaderBytes);
	heightMapOffset_ = heightMapOffset;

	macroMap_.assign(static_cast<std::size_t>(cellCount), 0u);
	if (heightMapOffset_ > 0u && std::uint64_t(heightMapOffset_) + cellCount <= totalSize) {
		device.seek(static_cast<long>(heightMapOffset_), Elv::Io::SeekOrigin::SET);
		device.read(macroMap_.data(), 1, static_cast<std::size_t>(cellCount));
	}

	valid_ = true;
	return true;
}

bool WoodsReader::parse(std::span<const std::byte> bytes)
{
	Euph::Io::ConstBufferDevice device(bytes);
	return open(device, bytes.size());
}

std::uint8_t WoodsReader::macroHeightAt(std::int32_t mapX, std::int32_t mapY) const noexcept
{
	if (!valid_ || macroMap_.empty())
		return 0u;
	const std::uint32_t cx = static_cast<std::uint32_t>(
		std::clamp<std::int32_t>(mapX, 0, static_cast<std::int32_t>(width_) - 1));
	const std::uint32_t cy = static_cast<std::uint32_t>(
		std::clamp<std::int32_t>(mapY, 0, static_cast<std::int32_t>(height_) - 1));
	return macroMap_[std::size_t(cy) * width_ + cx];
}

WoodsCellData WoodsReader::readCell(Elv::Io::Device& device, std::int32_t mapX,
									std::int32_t mapY) const
{
	WoodsCellData out;
	if (!valid_)
		return out;
	const std::uint32_t cx = static_cast<std::uint32_t>(
		std::clamp<std::int32_t>(mapX, 0, static_cast<std::int32_t>(width_) - 1));
	const std::uint32_t cy = static_cast<std::uint32_t>(
		std::clamp<std::int32_t>(mapY, 0, static_cast<std::int32_t>(height_) - 1));
	out.macroHeight = macroMap_[std::size_t(cy) * width_ + cx];

	const std::uint64_t entryPos = std::uint64_t(offsetTableStart_) +
								   (std::uint64_t(cy) * width_ + cx) * 4u;
	if (entryPos + 4u > totalSize_)
		return out;

	device.seek(static_cast<long>(entryPos), Elv::Io::SeekOrigin::SET);
	WoodsStream stream(device);
	std::uint32_t blockOffset = 0;
	stream >> blockOffset;
	if (blockOffset == 0u ||
		std::uint64_t(blockOffset) + kDataBlockHeaderBytes + kDetailGridBytes > totalSize_)
		return out;

	device.seek(static_cast<long>(blockOffset + kDataBlockHeaderBytes), Elv::Io::SeekOrigin::SET);
	device.read(out.detail.data(), 1, kDetailGridBytes);
	return out;
}

} // namespace Daggerfall
} // namespace Lotte
