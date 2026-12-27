#!/usr/bin/env bash
# bootstrap-mhlib.sh - template for a game repository (copy to <game>/scripts/).
#
# Builds the engine checked out at extern/MhLib (a git submodule) and installs it into a
# project-local prefix the game's build finds through CMAKE_PREFIX_PATH (CMake) or MhLib.pri
# (QMake). Re-run it after changing or bumping the engine: the engine build is incremental.
#
#   scripts/bootstrap-mhlib.sh            # Release
#   BUILD_TYPE=Debug scripts/bootstrap-mhlib.sh
#
# Requires what the engine requires to build, notably `dxc` (the engine's shaders are compiled
# at engine build time; see extern/MhLib/docs/graphics/OFFLINE_SHADERS.md). The game's own
# build needs none of that.
set -euo pipefail

game_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
engine="${game_root}/extern/MhLib"
build_type="${BUILD_TYPE:-Release}"
engine_build="${game_root}/build/mhlib-build-${build_type,,}"
prefix="${game_root}/build/mhlib-prefix"

[[ -f "${engine}/CMakeLists.txt" ]] || {
    echo "extern/MhLib is missing: git submodule update --init extern/MhLib" >&2
    exit 1
}

generator=()
command -v ninja >/dev/null 2>&1 && generator=(-G Ninja)

cmake -S "${engine}" -B "${engine_build}" "${generator[@]}" \
    -DCMAKE_BUILD_TYPE="${build_type}" \
    -DMHLIB_BUILD_TESTS=OFF \
    -DMHLIB_BUILD_WASMJIT_TESTS=OFF
cmake --build "${engine_build}" -j"$(nproc)"
cmake --install "${engine_build}" --prefix "${prefix}"

echo
echo "MhLib $(git -C "${engine}" describe --always --dirty) installed to ${prefix}"
echo "  CMake: cmake -S . -B build/game -DCMAKE_PREFIX_PATH=${prefix}"
echo "  QMake: MHLIB_PRI=$(find "${prefix}" -path '*/qmake/MhLib.pri' -print -quit)"
