\page mod_daggerfall Daggerfall

# Daggerfall

*The Elder Scrolls II: Daggerfall streaming 2D cell-grid plugin: clean-room readers for `WOODS.WLD`, `PAL.PAL` and `TEXTURE.XXX`, plus a disk-backed streaming cell grid with per-cell frustum culling*

**Status: Implemented.**

`Plugins/Daggerfall` is the seventh plugin ([`docs/PLUGINS.md`](../../docs/PLUGINS.md)). Completing
the spatial-partitioning quartet alongside [`Plugins/Bsp`](../Bsp/README.md) (BSP + PVS),
[`Plugins/Jkl`](../Jkl/README.md) (true 3D sectors/portals) and [`Plugins/Build`](../Build/README.md)
(2.5D sectors/portals), `Plugins/Daggerfall` demonstrates a **streaming 2D cell-grid open world**:
the 1000x500 Iliac Bay heightmap continent in `WOODS.WLD` is streamed cell by cell from disk around
the camera, evicted outside a bounded radius, and frustum-culled per cell.

**Clean room.** Written from scratch in C++20 against the published Daggerfall binary layouts,
reusing `Elv::Io::Device`, `Elv::Io::DataStream`, `Elv::Util::Aabb`, `Elv::Util::Frustum` and
`Lotte::Gfx::Rgba8Image`.

## Build and consumption

| Fact | Value |
|---|---|
| qmake target | `LotteDaggerfall` - `Plugins/Daggerfall/Daggerfall.pro`, shared library `libLotteDaggerfall` |
| Export macro | `MH_DAGGERFALL_API` (`DaggerfallLib.hpp`), defined by `MH_DAGGERFALL_EXPORT` in `Daggerfall.pro` |
| Links | Lotte (and through it Elvavena, Euphemy); no third-party dependency at all |
| Consumer hook | `include(Plugins/Daggerfall/Daggerfall.pri)` - puts `Plugins/` on the include path so `<Daggerfall/...>` resolves, adds `-lLotteDaggerfall`, pulls `Lotte.pri` |
| `Project.pro` subdir | `Daggerfall`, `.subdir = Plugins/Daggerfall`, `depends = Lotte` |

## Implemented

| File | What it holds |
|---|---|
| `DaggerfallLib.hpp` | The export macro (`MH_DAGGERFALL_API`) |
| `LteDaggerfallTex.hpp` / `.cpp` | `DaggerfallPalette` (`PAL.PAL` / `OLDPAL.PAL`) and `DaggerfallTextureFile` (`TEXTURE.XXX` 256-stride uncompressed records decoded to `Lotte::Gfx::Rgba8Image`) |
| `LteDaggerfallWoods.hpp` / `.cpp` | `WoodsReader`: indexes `WOODS.WLD` once (header + macro elevation map) and streams per-cell `5x5` detail blocks on demand through `Elv::Io::Device` |
| `LteDaggerfallGrid.hpp` / `.cpp` | `DaggerfallGrid`: streaming 2D cell-grid manager (`update` loads cells within `loadRadius` and evicts beyond `evictRadius`, returning `DaggerfallStreamDelta`) and per-cell frustum culler (`cull`) with crack-free boundary stitching and elevation/slope biome colouring |

`DaggerfallScene` (`Sandbox/DaggerfallScene.{hpp,cpp}`) hosts this plugin behind
`Sandbox::SceneSurface`: it drives `DaggerfallGrid::update` and `cull` each frame over the
streaming `WOODS.WLD` terrain, and wires a `Lotte::Scene::SceneGraph` alongside a live
`Lotte::Gfx::HiZOcclusionConsumer`.

## TODOs and known gaps

- [ ] **City blocks (`BLOCKS.BSA` `RMB`) and 3D buildings (`ARCH3D.BSA`) are not streamed yet.**
      Currently only the `WOODS.WLD` terrain cell grid is streamed; placing `RMB` town blocks and
      `ARCH3D` building meshes onto occupied cells is a clean next layer.
- [ ] **RLE-compressed and multi-frame `TEXTURE.XXX` records are not decoded yet.** Uncompressed
      single-frame terrain tiles (such as `TEXTURE.302`) are decoded.
- [ ] The tests live in `UnitTests` (`[daggerfall]`), not in a standalone plugin test binary.
