\page mod_jkl Jkl

# Jkl

*The Sith-engine 3D sector-portal level plugin: clean-room readers for `.gob`, `.jkl`, `.mat` and `.cmp`, and a recursive 3D portal-frustum culler*

**Status: Implemented.**

`Plugins/Jkl` is the fifth plugin ([`docs/PLUGINS.md`](../../docs/PLUGINS.md)). Where
[`Plugins/Bsp`](../Bsp/README.md) demonstrates a binary space partition with a precomputed PVS
matrix, `Plugins/Jkl` demonstrates a **true 3D convex sector-portal world**: levels are graphs of
3D polyhedral sectors connected by 3D polygon adjoins, culled at run time by recursively clipping
the view frustum through each visible portal.

**Clean room.** All four readers (`.gob` 2.0 archive, `.cmp` 256-colour palette, `.mat` 8-bit/16-bit
texture, `.jkl` ASCII level) and the portal culler were written from scratch in C++20 against the
published container layouts and the data files themselves, reusing `Elv::Io::DataStream`,
`Elv::Util::Aabb`, `Elv::Util::Plane`, `Elv::Util::Frustum` and `Lotte::Gfx::Rgba8Image`.

## Build and consumption

| Fact | Value |
|---|---|
| qmake target | `LotteJkl` - `Plugins/Jkl/Jkl.pro`, shared library `libLotteJkl` |
| Export macro | `MH_JKL_API` (`JklLib.hpp`), defined by `MH_JKL_EXPORT` in `Jkl.pro` |
| Links | Lotte (and through it Elvavena, Euphemy); no third-party dependency at all |
| Consumer hook | `include(Plugins/Jkl/Jkl.pri)` - puts `Plugins/` on the include path so `<Jkl/...>` resolves, adds `-lLotteJkl`, pulls `Lotte.pri` |
| `Project.pro` subdir | `Jkl`, `.subdir = Plugins/Jkl`, `depends = Lotte` |

## Implemented

| File | What it holds |
|---|---|
| `JklLib.hpp` | The export macro (`MH_JKL_API`) |
| `LteJklArchive.hpp` / `.cpp` | `GobArchive`: clean-room GOB 2.0 (`GOB `, version `0x14`) directory parser and on-demand entry reader over `Elv::Io::Device` |
| `LteJklMaterial.hpp` / `.cpp` | `JklColormap` (`.cmp` 256-entry RGB palette) and `JklMaterialImage` (`.mat` solid colour, 8-bit indexed and 16-bit RGB/RGBA textures decoded to `Lotte::Gfx::Rgba8Image`) |
| `LteJklMap.hpp` / `.cpp` | `JklMap::parse`: clean-room ASCII `.jkl` parser (`MATERIALS`, `GEORESOURCE` colormaps/vertices/texcoords/adjoins/surfaces, `SECTORS`, and `THINGS` `walkplayer` spawn) |
| `LteJklCull.hpp` / `.cpp` | `JklCuller`: triangulates drawable sector surfaces into one static vertex array (`JklVertex`), builds the directed portal graph from mirrored adjoins, locates the camera's sector (`sectorAt`), and runs recursive 3D portal-frustum clipping to emit `JklDrawList` in material batch order |

`JklScene` (`Sandbox/JklScene.{hpp,cpp}`) hosts this plugin behind `Sandbox::SceneSurface`: it
converts level vertices to Y-up space, rewrites one dynamic index buffer per frame from
`JklDrawList`, and populates a `Lotte::Scene::SceneGraph` (one leaf per material slot) paired with
a live `Lotte::Gfx::HiZOcclusionConsumer`.

## TODOs and known gaps

- [ ] **3DO prop meshes (`SECTION: THINGS`) are not instantiated yet.** Only static world sector
      geometry and the `walkplayer` spawn are parsed; doors, elevators and catwalk `.3do` props
      remain open.
- [ ] **Multi-cel animated `.mat` textures use cel 0.** Animated materials decode their first mip-0
      frame only.
- [ ] **Sector tints and dynamic COG scripting are not applied.** `JklSector::tint` and
      `ambientLight` are parsed and exposed for a renderer, while COG scripts are ignored.
- [ ] The tests live in `UnitTests` (`[jkl]`), not in a standalone plugin test binary.
