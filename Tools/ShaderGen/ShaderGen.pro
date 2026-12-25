TEMPLATE = app
TARGET = ShaderGen
CONFIG += console c++2a
CONFIG -= qt
CONFIG += link_pkgconfig

# Offline shader compilation and embedding (`offline-shaders-experiment`).
#
# This tool is the *only* thing in the tree that runs a shading-language compiler.
# It is built first (see Project.pro), reads Lotte/Shaders/shaders.manifest, and
# writes LotteShaders.cpp/.hpp into this subproject's build directory for Lotte to
# compile in. Nothing it produces depends on Qt: the modules are plain
# `const std::uint32_t` arrays, which is the point - the tree is scheduled to move
# to CMake, and a QRC-based embedder would not survive that move.
#
# SPIRV-Tools is a *build-time* dependency only. It ships the validator and the
# optimizer, and using the library instead of a `spirv-opt` binary is deliberate:
# the host's CLI may be older than the library (it was here: a 2018 build), and the
# bytes that get embedded have to be validated by the same version that optimizes
# them.
PKGCONFIG += SPIRV-Tools
# SPIRV-Cross is the *reporting* dependency: the statistics line measures the GLSL and HLSL
# text the two backends compile from the module, and the resource/interface counts come from
# the same reflection the backends use. Build-time only, like SPIRV-Tools.
LIBS += -lspirv-cross-core -lspirv-cross-glsl -lspirv-cross-hlsl

SOURCES += ShaderGen.cpp
DISTFILES += README.md

# Where the two language compilers come from. Both are ordinary command-line tools,
# looked up on `PATH` by default and overridable the way the rest of the tree
# overrides its tools:
#
#     qmake ShaderGen.pro DXC=/opt/dxc/bin/dxc NAGA=/usr/bin/naga
#
# `dxc` is the primary path (HLSL is the tree's primary shading language); `naga` is
# only invoked for a manifest entry that says `wgsl`.
isEmpty(DXC): DXC = dxc
isEmpty(NAGA): NAGA = naga
DEFINES += SHADERGEN_DXC=\\\"$$DXC\\\"
DEFINES += SHADERGEN_NAGA=\\\"$$NAGA\\\"
