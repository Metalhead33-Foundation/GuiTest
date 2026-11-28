TEMPLATE = subdirs

# NagaBridge is a cargo build (the C ABI over Naga plus the naga-cli binary);
# it has to be first because Lotte links the bridge and the tests compile their
# shader assets with the CLI.
# Order matters: Elvavena is a utility lib, Euphemy likely uses it
SUBDIRS = NagaBridge Elvavena Euphemy Lotte Haruka Kaldi KaldiGL KaldiGLES KaldiVK KaldiD3D11 KaldiD3D12 UnitTests Sandbox

KaldiGL.depends = Kaldi Elvavena
KaldiGLES.depends = Kaldi Elvavena
KaldiVK.depends = Kaldi Euphemy Elvavena
KaldiD3D11.depends = Kaldi
KaldiD3D12.depends = Kaldi
Euphemy.depends = Elvavena
Lotte.depends = NagaBridge Elvavena Euphemy Kaldi
Haruka.depends = Elvavena Euphemy

# UnitTests is the automated (Catch2) suite; Sandbox is the manual playground.
# UnitTests also links the KaldiVK stub to exercise VkUtil's format tables.
UnitTests.depends = NagaBridge Euphemy Elvavena Lotte Haruka KaldiVK
Sandbox.depends = NagaBridge Euphemy Elvavena Lotte Haruka

