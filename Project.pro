TEMPLATE = subdirs

# No shading-language compiler is vendored any more (`offline-shaders-experiment`):
# `ShaderGen` shells out to `dxc` (HLSL) or `naga` (WGSL), both external tools on
# PATH, and Lotte links only the modules it embedded. ShaderGen is therefore the
# first subproject - Lotte compiles its generated table in.
# Order matters: Elvavena is a utility lib, Euphemy likely uses it
SUBDIRS = ShaderGen Elvavena Euphemy Lotte Haruka Kaldi Sepha KaldiGL KaldiGLES KaldiVK KaldiD3D11 KaldiD3D12 SpirvAsm UnitTests Sandbox WasmJIT

KaldiGL.depends = Kaldi Elvavena
KaldiGLES.depends = Kaldi Elvavena
KaldiVK.depends = Kaldi Euphemy Elvavena
KaldiD3D11.depends = Kaldi
KaldiD3D12.depends = Kaldi
Euphemy.depends = Elvavena
# Lotte links no compiler: its shaders are embedded by ShaderGen at build time.
Lotte.depends = ShaderGen Elvavena Euphemy Kaldi
Haruka.depends = Elvavena Euphemy
# Sepha uses Elvavena/Euphemy's shared string, file and memory helpers; Kaldi is included
# header-only (`KldNativeWindow.hpp`) and is not a link dependency.
Sepha.depends = Elvavena Euphemy

# UnitTests is the automated (Catch2) suite; Sandbox is the manual playground.
# UnitTests also links the KaldiVK stub to exercise VkUtil's format tables.
UnitTests.depends = Euphemy Elvavena Lotte Haruka KaldiVK SpirvAsm Sepha
Sandbox.depends = Euphemy Elvavena Lotte Haruka Sepha
# WasmJIT is a nested subdirs project; its own subprojects depend on Elvavena/Euphemy.
WasmJIT.depends = Elvavena Euphemy

