TEMPLATE = subdirs

# No shading-language compiler is vendored any more (`offline-shaders-experiment`):
# `ShaderGen` shells out to `dxc` (HLSL) or `naga` (WGSL), both external tools on
# PATH, and Lotte links only the modules it embedded. ShaderGen is therefore the
# first subproject - Lotte compiles its generated table in.
# Order matters: Elvavena is a utility lib, Euphemy likely uses it
#
# Layout: the engine libraries live under `Lib/`, the plugins under `Plugins/`, the offline
# tools under `Tools/`, and only the harnesses (`UnitTests`, `Sandbox`) plus the nested
# `WasmJIT` project stay at the root. The subdir *names* are kept flat (`Elvavena`, not `Lib/Elvavena`) because every
# `depends` and qmake variable below is keyed by the name; `.subdir` is what carries the
# path.
SUBDIRS = ShaderGen Elvavena Euphemy Lotte Gltf Assimp Procedural Bsp Jkl Build Daggerfall Scripting Haruka Kaldi Sepha KaldiGL KaldiGLES KaldiVK KaldiD3D11 KaldiD3D12 SpirvAsm AssetConverter AssetPacker VoiceAnalyser ScriptingGen UnitTests Sandbox WasmJIT

ShaderGen.subdir = Tools/ShaderGen
AssetConverter.subdir = Tools/AssetConverter
AssetPacker.subdir = Tools/AssetPacker
Elvavena.subdir = Lib/Elvavena
Euphemy.subdir = Lib/Euphemy
Lotte.subdir = Lib/Lotte
Haruka.subdir = Lib/Haruka
Kaldi.subdir = Lib/Kaldi
Sepha.subdir = Lib/Sepha
KaldiGL.subdir = Lib/KaldiGL
KaldiGLES.subdir = Lib/KaldiGLES
KaldiVK.subdir = Lib/KaldiVK
KaldiD3D11.subdir = Lib/KaldiD3D11
KaldiD3D12.subdir = Lib/KaldiD3D12
SpirvAsm.subdir = Lib/SpirvAsm
Gltf.subdir = Plugins/Gltf
Assimp.subdir = Plugins/Assimp
Procedural.subdir = Plugins/Procedural
Bsp.subdir = Plugins/Bsp
Jkl.subdir = Plugins/Jkl
Build.subdir = Plugins/Build
Daggerfall.subdir = Plugins/Daggerfall
Scripting.subdir = Plugins/Scripting

KaldiGL.depends = Kaldi Elvavena
KaldiGLES.depends = Kaldi Elvavena
KaldiVK.depends = Kaldi Euphemy Elvavena
KaldiD3D11.depends = Kaldi
KaldiD3D12.depends = Kaldi
Euphemy.depends = Elvavena
# Lotte links no compiler: its shaders are embedded by ShaderGen at build time.
Lotte.depends = ShaderGen Elvavena Euphemy Kaldi
# The plugins (`docs/PLUGINS.md`): optional modules that plug into Lotte's types through the
# shared headers. The glTF and Assimp importers are the first two; the procedural-material
# recipe library is the third. Sandbox, the converter and the tests link them at run time.
Gltf.depends = Lotte
Assimp.depends = Lotte
Procedural.depends = Lotte
Bsp.depends = Lotte
Jkl.depends = Lotte
Build.depends = Lotte
Daggerfall.depends = Lotte
Scripting.depends = Elvavena Euphemy WasmJIT
# The converter links the built Lotte plus the two importer plugins: it converts glTF and
# Assimp-readable files, so it is the tool that needs `Plugins/Gltf` and `Plugins/Assimp`.
AssetConverter.depends = Lotte Gltf Assimp
# The packer writes `.epak` containers, so it links Euphemy (libzstd).
AssetPacker.depends = Euphemy
VoiceAnalyser.subdir = Tools/VoiceAnalyser
VoiceAnalyser.depends = Lotte Euphemy
ScriptingGen.subdir = Tools/ScriptingGen
Haruka.depends = Elvavena Euphemy
# Sepha uses Elvavena/Euphemy's shared string, file and memory helpers; Kaldi is included
# header-only (`KldNativeWindow.hpp`) and is not a link dependency.
Sepha.depends = Elvavena Euphemy

# UnitTests is the automated (Catch2) suite; Sandbox is the manual playground.
# UnitTests also links the KaldiVK stub to exercise VkUtil's format tables.
UnitTests.depends = Euphemy Elvavena Lotte Gltf Assimp Procedural Bsp Jkl Build Daggerfall Scripting ScriptingGen Haruka KaldiVK SpirvAsm Sepha
Sandbox.depends = Euphemy Elvavena Lotte Gltf Assimp Procedural Bsp Jkl Build Daggerfall Scripting ScriptingGen Haruka Sepha
# WasmJIT is a nested subdirs project; its own subprojects depend on Elvavena/Euphemy.
WasmJIT.depends = Elvavena Euphemy

