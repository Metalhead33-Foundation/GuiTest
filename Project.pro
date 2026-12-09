TEMPLATE = subdirs

# No shading-language compiler is vendored any more (`offline-shaders-experiment`):
# `ShaderGen` shells out to `dxc` (HLSL) or `naga` (WGSL), both external tools on
# PATH, and Lotte links only the modules it embedded. ShaderGen is therefore the
# first subproject - Lotte compiles its generated table in.
# Order matters: Elvavena is a utility lib, Euphemy likely uses it
SUBDIRS = ShaderGen Elvavena Euphemy Lotte Haruka Kaldi Sepha KaldiGL KaldiGLES KaldiVK KaldiD3D11 KaldiD3D12 SpirvAsm UnitTests Sandbox

KaldiGL.depends = Kaldi Elvavena
KaldiGLES.depends = Kaldi Elvavena
KaldiVK.depends = Kaldi Euphemy Elvavena
KaldiD3D11.depends = Kaldi
KaldiD3D12.depends = Kaldi
Euphemy.depends = Elvavena
# Lotte links no compiler: its shaders are embedded by ShaderGen at build time.
Lotte.depends = ShaderGen Elvavena Euphemy Kaldi
Haruka.depends = Elvavena Euphemy
# Sepha takes exactly one thing from Kaldi - the `Kld::SystemWindowInfo` header - so the
# dependency is an include path, not a library. It links nothing else of ours.
Sepha.depends = Kaldi

# UnitTests is the automated (Catch2) suite; Sandbox is the manual playground.
# UnitTests also links the KaldiVK stub to exercise VkUtil's format tables.
UnitTests.depends = Euphemy Elvavena Lotte Haruka KaldiVK SpirvAsm Sepha
Sandbox.depends = Euphemy Elvavena Lotte Haruka Sepha

