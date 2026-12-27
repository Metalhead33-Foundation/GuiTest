#!/usr/bin/env bash
# Packaging check: builds examples/consumer against an *installed* MhLib, the way a game in a
# separate repository does, and proves the shipped layout is self-contained.
#
#   examples/consumer/check.sh [<mhlib-build-dir>]      (default: build/cmake-release)
#
# Registered as CTest `MhLib.consumer` (label `packaging`). Every artefact stays under
# <mhlib-build-dir>/consumer/. Steps:
#   1. install the MhLib build into a staging prefix, then MOVE the prefix (relocatability);
#   2. check the installed consumer files: MhLibConfig.cmake, MhLibDeploy.cmake, MhLib.pri,
#      mhlib.pc and wasmjit.pc (the .pc files must resolve to the moved prefix);
#   3. CMake consumer: configure, build, run with --require-local, install as a game directory,
#      hide the prefix, and run the installed game again - it must need nothing but its directory;
#   4. QMake consumer (when qmake6 exists): build through MhLib.pri and run with --require-local.
set -euo pipefail

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source_root="$(cd "${script_dir}/../.." && pwd)"
mhlib_build="$(cd "${1:-${source_root}/build/cmake-release}" && pwd)"
work="${mhlib_build}/consumer"
staging="${work}/prefix.staging"
prefix="${work}/prefix"
logs="${work}/logs"

step() { printf '\n== %s\n' "$*"; }
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
run_logged() { # run_logged <log-name> <command...>
    local log="${logs}/$1.log"; shift
    if ! "$@" >"${log}" 2>&1; then
        tail -n 40 "${log}" >&2
        fail "$(basename "${log}") (full log: ${log})"
    fi
}

rm -rf "${work}"
mkdir -p "${logs}"

step "1. Install MhLib into a staging prefix, then move it"
run_logged install cmake --install "${mhlib_build}" --prefix "${staging}"
mv "${staging}" "${prefix}"

config="$(find "${prefix}" -path '*/cmake/MhLib/MhLibConfig.cmake' -print -quit)"
pri="$(find "${prefix}" -path '*/qmake/MhLib.pri' -print -quit)"
pc_dir="$(dirname "$(find "${prefix}" -path '*/pkgconfig/mhlib.pc' -print -quit)")"
[[ -n "${config}" ]] || fail "MhLibConfig.cmake was not installed"
[[ -f "$(dirname "${config}")/MhLibDeploy.cmake" ]] || fail "MhLibDeploy.cmake was not installed"
[[ -n "${pri}" ]] || fail "MhLib.pri was not installed"
[[ -f "${pc_dir}/mhlib.pc" ]] || fail "mhlib.pc was not installed"
echo "prefix: ${prefix}"

step "2. pkg-config files resolve to the moved prefix"
if command -v pkg-config >/dev/null 2>&1; then
    for package in mhlib wasmjit; do
        flags="$(PKG_CONFIG_PATH="${pc_dir}" pkg-config --cflags --libs "${package}")"
        echo "${package}: ${flags}"
        canonical_prefix="$(cd "${prefix}" && pwd -P)"
        include_dir="$(PKG_CONFIG_PATH="${pc_dir}" pkg-config --variable=includedir "${package}")"
        [[ -d "${include_dir}" ]] || fail "${package}.pc includedir does not exist: ${include_dir}"
        [[ "$(cd "${include_dir}" && pwd -P)" == "${canonical_prefix}"/* ]] \
            || fail "${package}.pc does not point into the moved prefix: ${include_dir}"
    done
else
    echo "SKIP: pkg-config not found"
fi

generator=()
command -v ninja >/dev/null 2>&1 && generator=(-G Ninja)

step "3a. CMake consumer: configure, build, run from the build directory"
cmake_build="${work}/cmake-build"
run_logged cmake-configure cmake -S "${script_dir}" -B "${cmake_build}" "${generator[@]}" \
    -DCMAKE_PREFIX_PATH="${prefix}" -DCMAKE_BUILD_TYPE=Release
run_logged cmake-build cmake --build "${cmake_build}" -j"$(nproc)"
env -u LD_LIBRARY_PATH "${cmake_build}/MhLibConsumer" --require-local

step "3b. CMake consumer: install as a game directory and run it without the prefix"
game="${work}/game"
run_logged cmake-install cmake --install "${cmake_build}" --prefix "${game}"
[[ -f "${game}/libKaldiVK.so" ]] || fail "the installed game directory has no libKaldiVK.so"
mv "${prefix}" "${prefix}.hidden"
trap 'if [[ -d "${prefix}.hidden" ]]; then mv "${prefix}.hidden" "${prefix}"; fi' EXIT
env -u LD_LIBRARY_PATH "${game}/MhLibConsumer" --require-local
mv "${prefix}.hidden" "${prefix}"
trap - EXIT
if command -v readelf >/dev/null 2>&1; then
    readelf -d "${game}/MhLibConsumer" | grep -E 'RUNPATH|RPATH' || true
fi

step "4. QMake consumer through MhLib.pri"
qmake_bin="$(command -v qmake6 || true)"
[[ -z "${qmake_bin}" && -x /usr/bin/qmake6 ]] && qmake_bin=/usr/bin/qmake6
if [[ -n "${qmake_bin}" ]]; then
    qmake_build="${work}/qmake-build"
    mkdir -p "${qmake_build}"
    # An empty stash stops qmake from walking up into a .qmake.stash outside build/.
    : >"${qmake_build}/.qmake.stash"
    (
        cd "${qmake_build}"
        run_logged qmake env QMAKE="${qmake_bin}" "${qmake_bin}" "${script_dir}/consumer.pro" \
            "MHLIB_PRI=${pri}"
        run_logged qmake-build env MAKE=/usr/bin/make /usr/bin/make -j"$(nproc)" \
            QMAKE="${qmake_bin}"
    )
    env -u LD_LIBRARY_PATH "${qmake_build}/MhLibConsumer" --require-local
else
    echo "SKIP: qmake6 not found"
fi

printf '\nMhLib consumer packaging check: OK\n'
