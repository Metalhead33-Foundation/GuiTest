TEMPLATE = lib
TARGET = Haruka
CONFIG += shared c++2a
CONFIG -= qt

LIBS += -lsndfile -lsamplerate -lopenmpt
# PortAudio is optional, the same way Euphemy treats io_uring: when pkg-config finds
# it the output device is compiled and linked, and `MH_HAS_PORTAUDIO` is defined.
# Without it `IO/HrkPortAudioDevice.cpp` still builds, as a device that reports why it
# cannot work, so consumers never need a conditional of their own.
CONFIG += link_pkgconfig
system(pkg-config --exists portaudio-2.0) {
    PKGCONFIG += portaudio-2.0
    DEFINES += MH_HAS_PORTAUDIO
}
# Haruka exposes Euphemy's resampler, sound-file and FFT-convolution wrappers, so
# it links against Euphemy (and Elvavena transitively) as well.
LIBS += -L$$OUT_PWD/../Elvavena -lElvavena
LIBS += -L$$OUT_PWD/../Euphemy -lEuphemy
INCLUDEPATH += $$PWD/..

DEFINES += MH_HARUKA_EXPORT
# Avoid build errors with no files:
SOURCES +=  \
    Core/HrkAmbisonicPanner.cpp \
    Core/HrkAudioError.cpp \
    Core/HrkMatrixPanner.cpp \
    Core/HrkMixer.cpp \
    Core/HrkProxyPlayable.cpp \
    Core/HrkResampler.cpp \
    Core/HrkSoundPlayer.cpp \
    Core/HrAudioScene.cpp \
    IO/HrkWaveMetadata.cpp \
    FX/HrkConvolver.cpp \
    FX/HrkEffectSlot.cpp \
    FX/HrkImpulseGenerator.cpp \
    IO/HrkModuleStreamer.cpp \
    IO/HrkPlaybackState.cpp \
    IO/HrkPlaybackStatePlayable.cpp \
    IO/HrkPortAudioDevice.cpp \
    IO/HrkRingBufferedStreamer.cpp \
    IO/HrkSoundBuffer.cpp \
    IO/HrkSoundSource.cpp \
    IO/HrkSoundStreamer.cpp
HEADERS += \
    Core/HrkAmbisonicPanner.hpp \
    Core/HrkAudioError.hpp \
    Core/HrkAudioPacket.hpp \
    Core/HrkMatrixPanner.hpp \
    Core/HrkMixer.hpp \
    Core/HrkPlayable.hpp \
    Core/HrkProxyPlayable.hpp \
    Core/HrkResampler.hpp \
    Core/HrkSoundPlayer.hpp \
    Core/HrAudioScene.hpp \
    IO/HrkWaveMetadata.hpp \
    FX/HrkAudioEffect.hpp \
    FX/HrkClampEffect.hpp \
    FX/HrkConvolver.hpp \
    FX/HrkCrushEffect.hpp \
    FX/HrkEffectSlot.hpp \
    FX/HrkImpulseGenerator.hpp \
    FX/HrkImpulseResponse.hpp \
    FX/HrkSampleLevelEffect.hpp \
    HarukaLib.hpp \
    IO/HrkModuleStreamer.hpp \
    IO/HrkPlaybackState.hpp \
    IO/HrkPlaybackStatePlayable.hpp \
    IO/HrkPortAudioDevice.hpp \
    IO/HrkRingBufferedStreamer.hpp \
    IO/HrkSoundBuffer.hpp \
    IO/HrkSoundSource.hpp \
    IO/HrkSoundStreamer.hpp

DISTFILES += \
    Haruka.pri \
    README.md
