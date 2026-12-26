---
name: mhlib-reuse-and-binary-io
description: >-
  Use whenever authoring, refactoring, or reviewing C++ code in MhLib (`Lib/`, `Plugins/`,
  `Sandbox/`, `UnitTests/`) that parses, writes, or tests binary formats, endian-encoded headers,
  byte buffers, image/pixel containers, interpolation/dithering helpers, or any foundation utility
  that may already exist in `Elvavena` or `Euphemy`.
---

# MhLib Reuse & Binary I/O

Before writing any binary parser, serializer, synthetic test payload builder, byte buffer, pixel
converter, math helper, or container, check `docs/REUSE.md` §7.1 and use the existing owner.

## Never Write These

Do not define free functions or lambdas such as `readLe16`/`readLe32`/`readLe64`,
`writeLe16`/`writeLe32`/`writeLe64`, `readBe*`/`writeBe*`, `putLE*`/`putBE*`, `putU*`/`getU*`,
`appendU16`/`appendU32`/`appendLe*`, `readWord`/`writeWord`, or manual byte-shift/`memcpy` integer
codecs in `Lib/`, `Plugins/`, `Sandbox/`, or `UnitTests/`. `UnitTests "[docs]"` enforces this ban
automatically.

## Canonical Binary I/O Recipes

Always pass endianness explicitly (`Elv::Io::DataStream` defaults to `Elv::Util::Endian::Big`).

### 1. Read-only `std::span<const std::byte>` (`ConstBufferDevice`)

Validate the remaining buffer size **before** reading so you never rely on silent short reads:

```cpp
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>

if (bytes.size() < 12) {
    return false;
}
Euph::Io::ConstBufferDevice dev(bytes.subspan(0, 12));
Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::ConstBufferDevice> stream(dev);
std::array<char, 4> magic{};
std::uint32_t version = 0;
std::uint32_t crc = 0;
stream >> magic >> version >> crc;
```

### 2. Fixed-size writable header / buffer, zero heap allocation (`StaticBufferWrapper`)

```cpp
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Euphemy/Io/EuphBufferDevice.hpp>

std::array<std::byte, 12> header{};
Euph::Io::StaticBufferWrapper dev(header.data(), header.size());
Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::StaticBufferWrapper> stream(dev);
stream << std::array<char, 4>{'E', 'S', 'A', 'V'} << version << crc;
```

### 3. Growable writable buffer / synthetic test payload (`MemoryDevice`)

```cpp
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>

Euph::Io::MemoryDevice dev(Elv::Io::Mode::READ_WRITE);
Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::MemoryDevice> stream(dev);
stream << std::array<char, 4>{'R', 'I', 'F', 'F'} << payloadSize
       << std::span<const std::byte>(payload.data(), payload.size());
```

### 4. Already holding an `Elv::Io::Device&`

```cpp
#include <Elvavena/Io/ElvDataStream.hpp>

Elv::Io::DataStream<Elv::Util::Endian::Little> stream(device);
stream << magic << version << vendorId << deviceId << static_cast<std::uint32_t>(bytes.size());
```

- Inside `Lib/Elvavena/` (which sits below `Euphemy`), wrap a local `DeviceLike` struct around
  `std::vector<std::byte>&` or `std::span<const std::byte>`.
- For bit-packed protocols, use `Elv::Io::BitReader`/`BitWriter` (`<Elvavena/Io/ElvBitStream.hpp>`).
- For a single in-place byte swap (for example before hashing), use
  `Elv::Util::convert_endian<Elv::Util::Endian::Native, Elv::Util::Endian::Little>(word)`
  (`<Elvavena/Util/Serialization/ElvEndianness.hpp>`).

## `DataStream` Gotchas

1. **Default endianness is `Endian::Big`.** Always spell out `Elv::Util::Endian::Little` or
   `Elv::Util::Endian::Big`.
2. **Raw bytes vs. length-prefixed containers.** `std::array<char|std::byte|std::uint8_t, N>` and
   `std::span<const std::byte>` transfer raw bytes with no prefix. `std::vector<T>`,
   `std::string`, and `std::string_view` transfer a `uint32_t` length prefix (and strings include a
   trailing NUL byte).
3. **Bounds checks come first.** Check `dev.size()` / `dev.tell()` or `span.size()` before reading.

## Other Commonly Reinvented Owners (`docs/REUSE.md` §7.1)

- 2D image / pixel buffer: `Euph::Media::Image::Image2D<PixelRGBA_U8>` (`EuphImage.hpp`),
  `PixelRGBA_U8::fromKernel`/`toKernel` (`EuphPixelFormat.hpp`)
- Normalization / unorm8: `ElvNormDenorm.hpp`, `ElvMathUtil.hpp` (`toUnorm8`, `fromUnorm8`,
  `clamp01`, `smoothStep`)
- Interpolation / dithering / luma: `ElvInterpolation.hpp`, `ElvDither.hpp`, `ElvBlueNoise.hpp`,
  `ElvLuminance.hpp`
- FFT / strings / virtual memory: `ElvFft.hpp`, `ElvStringUtil.hpp`, `EuphVirtualMemory.hpp`

## Verification

After editing any C++ file in the repo, run:

```bash
timeout 60 env LD_LIBRARY_PATH=build/Desktop-Debug/Lib/Elvavena:build/Desktop-Debug/Lib/Euphemy:build/Desktop-Debug/Lib/Lotte:build/Desktop-Debug/Plugins/Gltf:build/Desktop-Debug/Plugins/Assimp:build/Desktop-Debug/Plugins/Procedural:build/Desktop-Debug/Plugins/Bsp:build/Desktop-Debug/Plugins/Jkl:build/Desktop-Debug/Plugins/Build:build/Desktop-Debug/Plugins/Daggerfall:build/Desktop-Debug/Lib/Haruka:build/Desktop-Debug/Lib/Sepha:build/Desktop-Debug/Lib/KaldiVK:build/Desktop-Debug/Lib/Kaldi \
  ./build/Desktop-Debug/UnitTests/UnitTests "[docs]"
```
