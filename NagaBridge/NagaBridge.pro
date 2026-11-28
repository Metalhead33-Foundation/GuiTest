# Builds the two Rust artefacts the rest of the tree consumes:
#
#   * `libnaga_bridge.so` - the C ABI over Naga (`include/NagaBridge.h`) that
#     Lotte links at run time, so shader compilation needs no Rust at build time
#     for anything except this subproject;
#   * `naga` - the `naga-cli` binary that the UnitTests shader-asset rule and the
#     Sandbox's offline-shader smoke use at build time.
#
# Both are cargo builds, and both write under the build tree
# (`$$OUT_PWD/../naga-bridge` and `$$OUT_PWD/../naga-cli`), never into the source
# tree - the "no artefacts outside build/" rule applies to Rust output too.
#
# cargo is a host tool and is resolved once, here. Override it when it is not on
# PATH (or when a specific toolchain must be used):
#
#     qmake NagaBridge.pro NAGA_CARGO=/path/to/cargo
#
# The first build needs network access: Naga's own dependencies come from
# crates.io. Naga itself is the vendored submodule under `extern/wgpu`.
TEMPLATE = aux

CARGO = $$NAGA_CARGO
isEmpty(CARGO): CARGO = $$(NAGA_CARGO)
isEmpty(CARGO): CARGO = $$system(which cargo 2>/dev/null)
isEmpty(CARGO) {
    error("cargo was not found; install a Rust toolchain or pass NAGA_CARGO=/path/to/cargo")
}

NAGA_BRIDGE_DIR = $$clean_path($$OUT_PWD/../naga-bridge)
NAGA_CLI_DIR = $$clean_path($$OUT_PWD/../naga-cli)
NAGA_BRIDGE_MANIFEST = $$PWD/Cargo.toml
# `-p naga-cli` selects the package inside the vendored wgpu workspace. The
# workspace's `rust-toolchain.toml` applies to its own directory, not to this
# one, so the toolchain is whatever `cargo` resolves here.
NAGA_CLI_MANIFEST = $$PWD/../extern/wgpu/Cargo.toml

win32: NAGA_BRIDGE_LIB = $$NAGA_BRIDGE_DIR/release/naga_bridge.dll
else:macx: NAGA_BRIDGE_LIB = $$NAGA_BRIDGE_DIR/release/libnaga_bridge.dylib
else: NAGA_BRIDGE_LIB = $$NAGA_BRIDGE_DIR/release/libnaga_bridge.so

win32: NAGA_CLI_EXE = $$NAGA_CLI_DIR/release/naga.exe
else: NAGA_CLI_EXE = $$NAGA_CLI_DIR/release/naga

naga_bridge.target = $$NAGA_BRIDGE_LIB
naga_bridge.depends = $$NAGA_BRIDGE_MANIFEST $$PWD/src/lib.rs
naga_bridge.commands = CARGO_TARGET_DIR=$$NAGA_BRIDGE_DIR $$CARGO build --release --manifest-path $$NAGA_BRIDGE_MANIFEST
QMAKE_EXTRA_TARGETS += naga_bridge

naga_cli.target = $$NAGA_CLI_EXE
naga_cli.depends = $$NAGA_CLI_MANIFEST
naga_cli.commands = CARGO_TARGET_DIR=$$NAGA_CLI_DIR $$CARGO build --release --manifest-path $$NAGA_CLI_MANIFEST -p naga-cli
QMAKE_EXTRA_TARGETS += naga_cli

# `TEMPLATE = aux` builds `first`; make it wait for both cargo invocations.
first.depends = $(first) naga_bridge naga_cli
QMAKE_EXTRA_TARGETS += first

DISTFILES += \
    Cargo.toml \
    include/NagaBridge.h \
    README.md \
    src/lib.rs
