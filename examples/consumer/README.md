# MhLib consumer template

The smallest program that uses an **installed** MhLib from outside this repository, in both
build systems a game is likely to use - and the starting point for a new game repository.

| File | Purpose |
|---|---|
| `main.cpp` | Records a buffer through Lotte (link time), then loads the Kaldi backends and the WasmJIT code generator by bare soname and reports where each came from (run time). |
| `CMakeLists.txt` | CMake consumer: `find_package(MhLib 1.0 CONFIG REQUIRED)`, `MhLib::Lotte`, `mhlib_deploy_runtime()`. |
| `consumer.pro` | QMake consumer: `include(<prefix>/<libdir>/qmake/MhLib.pri)` with `CONFIG += mhlib_deploy`. |
| `check.sh` | The engine-side packaging check (CTest `MhLib.consumer`, label `packaging`). |
| `scripts/bootstrap-mhlib.sh` | For a game repository: build `extern/MhLib` and install it into `build/mhlib-prefix`. |
| `GAME_AGENTS.md` | For a game repository: agent rules, copied to the game's root as `AGENTS.md`. |

## What an installed MhLib provides

`cmake --install build/cmake-release --prefix <prefix>` produces a relocatable prefix (every
consumer file finds the prefix relative to itself, so it can be moved or copied whole):

| Path under `<prefix>` | For |
|---|---|
| `include/MhLib/<Module>/...` | Headers; the include root is `include/MhLib`, so `<Lotte/...>` resolves as in-tree. |
| `<libdir>/MhLib/` | Every shared object: libraries, Kaldi backends, WasmJIT generators. |
| `<libdir>/cmake/MhLib/` | `MhLibConfig.cmake` (`MhLib::*`, `WasmJIT::*` targets) and `MhLibDeploy.cmake`. |
| `<libdir>/qmake/MhLib.pri` | QMake: `MHLIB_MODULES` selects libraries, `CONFIG += mhlib_deploy` deploys. |
| `<libdir>/pkgconfig/mhlib.pc` | pkg-config: the core libraries; plugins are extra `-l` flags. |
| `bin/MhLib/` | Offline tools (`AssetPacker`, `AssetConverter`, `ScriptingGen`, `ShaderGen`, ...). |

## The shipped layout

A shipped game is one directory: the executable and every engine shared object side by side,
as in Unreal (1998) and Unreal Tournament (1999). A bare soname such as `libKaldiVK.so` is looked
up in the executable's directory first (`Elv::Util::resolveModulePath`), then by the loader. Both
build flavours set the binary's RPATH to `$ORIGIN` and copy the runtime beside it after each
build, so the build directory already has the shipped layout:

```sh
cmake -S . -B build -DCMAKE_PREFIX_PATH=<prefix>
cmake --build build
cmake --install build --prefix /tmp/MyGame     # /tmp/MyGame/MhLibConsumer + every engine .so
```

`check.sh` proves it: it installs MhLib, moves the prefix, builds both consumers, installs the
CMake one as a game directory, **hides the prefix**, and runs the game with `--require-local`.

## Starting a game repository

Recommended: the engine as a pinned, editable submodule, built into a project-local prefix.

```sh
git submodule add <mhlib-url> extern/MhLib
cp extern/MhLib/examples/consumer/{CMakeLists.txt,main.cpp} .          # or consumer.pro
mkdir -p scripts && cp extern/MhLib/examples/consumer/scripts/bootstrap-mhlib.sh scripts/
cp extern/MhLib/examples/consumer/GAME_AGENTS.md AGENTS.md            # then fill it in
echo build/ >> .gitignore
scripts/bootstrap-mhlib.sh
cmake -S . -B build/game -DCMAKE_PREFIX_PATH=build/mhlib-prefix && cmake --build build/game
```

Why this shape:

- **Pinned:** the game records the exact engine commit it was built and tested against.
- **Installed, not compiled in:** the game's build compiles game code only; the engine's own
  build-time requirements (`dxc` for the embedded shaders) are needed only when the engine is
  rebuilt by `bootstrap-mhlib.sh`.
- **Editable:** an engine gap found while making the game is fixed in the submodule on a topic
  branch, tested by the engine's own rules, committed separately, merged upstream, and the
  submodule pointer is bumped. `GAME_AGENTS.md` spells the procedure out for agents.
- **Readable:** agents read the engine's documentation and headers at the pinned commit.

`add_subdirectory(extern/MhLib)` also works - every target has the same `MhLib::` alias in-tree -
but it makes the engine part of the game's build graph and its toolchain requirements.
