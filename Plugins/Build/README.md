\page mod_build Build

# Build

*The Build Engine 2.5D sector-portal level plugin: clean-room readers for `.MAP` v7, `.ART` v1 and `PALETTE.DAT`, concave/holed sector triangulation with slopes, and recursive portal-frustum culling*

**Status: Implemented.**

`Plugins/Build` is the sixth plugin ([`docs/PLUGINS.md`](../../docs/PLUGINS.md)). Alongside
[`Plugins/Bsp`](../Bsp/README.md) (BSP + PVS) and [`Plugins/Jkl`](../Jkl/README.md) (true 3D
sectors/portals), `Plugins/Build` demonstrates a **classic 2.5D sector-portal engine** (Duke
Nukem 3D): arbitrarily shaped 2D wall loops with islands/holes, sloped floors and ceilings,
parallax sky cutouts, and red-wall portal links.

**Clean room.** Every parser (`.MAP` v7, `.ART` v1 column-major tile transpose, 6-bit VGA
`PALETTE.DAT`), the hole-bridging ear-clipping triangulator, and the recursive portal-frustum
culler were written from scratch in C++20 against the published format specification, reusing
`Elv::Io::DataStream`, `Elv::Util::Aabb`, `Elv::Util::Plane`, `Elv::Util::Frustum` and
`Lotte::Gfx::Rgba8Image`.

## Build and consumption

| Fact | Value |
|---|---|
| qmake target | `LotteBuild` - `Plugins/Build/Build.pro`, shared library `libLotteBuild` |
| Export macro | `MH_BUILD_API` (`BuildLib.hpp`), defined by `MH_BUILD_EXPORT` in `Build.pro` |
| Links | Lotte (and through it Elvavena, Euphemy); no third-party dependency at all |
| Consumer hook | `include(Plugins/Build/Build.pri)` - puts `Plugins/` on the include path so `<Build/...>` resolves, adds `-lLotteBuild`, pulls `Lotte.pri` |
| `Project.pro` subdir | `Build`, `.subdir = Plugins/Build`, `depends = Lotte` |

## Implemented

| File | What it holds |
|---|---|
| `BuildLib.hpp` | The export macro (`MH_BUILD_API`) |
| `LteBuildArt.hpp` / `.cpp` | `BuildPalette` (6-bit VGA `PALETTE.DAT` to RGB8) and `BuildArtBank` (`.ART` v1 column-major 8-bit tiles transposed to row-major `Lotte::Gfx::Rgba8Image`) |
| `LteBuildMap.hpp` / `.cpp` | `BuildMap::parse` (`.MAP` v7 header, sectors, walls, sprite count validation) and `BuildMap::heightAt` (exact sloped floor/ceiling height evaluation) |
| `LteBuildCull.hpp` / `.cpp` | `BuildCuller`: emits solid/upper/lower walls, hole-bridged ear-clipped sloped floors and ceilings (skipping parallax sky caps), builds the portal graph, locates the camera's sector (`sectorAt`), and runs recursive portal-frustum clipping into `BuildDrawList` |

`BuildScene` (`Sandbox/BuildScene.{hpp,cpp}`) hosts this plugin behind `Sandbox::SceneSurface`: it
uploads the triangulated world geometry once, rewrites one dynamic index buffer per frame from
`BuildDrawList`, and populates a `Lotte::Scene::SceneGraph` (one leaf per `picnum` batch) paired
with a live `Lotte::Gfx::HiZOcclusionConsumer`.

## TODOs and known gaps

- [ ] **Sprites and masked/transparent walls are not rendered yet.** Only solid/portal wall quads
      and floor/ceiling caps are emitted; billboard/wall/floor sprites and `overPicnum` masked
      walls remain open.
- [ ] **Sector effectors and palette swaps (`LOOKUP.DAT`) are not applied.** Levels render with
      their base `PALETTE.DAT` colours and static geometry.
- [ ] The tests live in `UnitTests` (`[build]`), not in a standalone plugin test binary.
