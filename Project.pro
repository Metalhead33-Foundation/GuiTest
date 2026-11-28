TEMPLATE = subdirs

# NagaBridge is a cargo build (the C ABI over Naga plus the naga-cli binary);
# it has to be first because Lotte links the bridge and the tests compile their
# shader assets with the CLI.
# Order matters: Elvavena is a utility lib, Euphemy likely uses it
# `ShaderGen` is the offline shader compiler (`offline-shaders-experiment`): it turns
# `Lotte/Shaders/shaders.manifest` into the byte arrays Lotte links, so it must be
# built before Lotte - and after NagaBridge, whose `naga-cli` it uses for a `wgsl`
# manifest entry.
SUBDIRS = NagaBridge ShaderGen Elvavena Euphemy Lotte Haruka Kaldi KaldiGL KaldiGLES KaldiVK KaldiD3D11 KaldiD3D12 UnitTests Sandbox

KaldiGL.depends = Kaldi Elvavena
KaldiGLES.depends = Kaldi Elvavena
KaldiVK.depends = Kaldi Euphemy Elvavena
KaldiD3D11.depends = Kaldi
KaldiD3D12.depends = Kaldi
Euphemy.depends = Elvavena
# Lotte links no compiler: its shaders are embedded by ShaderGen at build time.
# NagaBridge stays in the list because the generation step uses `naga-cli` when the
# manifest contains a WGSL entry.
Lotte.depends = NagaBridge ShaderGen Elvavena Euphemy Kaldi
Haruka.depends = Elvavena Euphemy

# UnitTests is the automated (Catch2) suite; Sandbox is the manual playground.
# UnitTests also links the KaldiVK stub to exercise VkUtil's format tables.
UnitTests.depends = NagaBridge Euphemy Elvavena Lotte Haruka KaldiVK
Sandbox.depends = NagaBridge Euphemy Elvavena Lotte Haruka

