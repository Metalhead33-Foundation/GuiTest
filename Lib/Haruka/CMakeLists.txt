find_package(SndFile REQUIRED)
find_package(SampleRate REQUIRED)
find_package(OpenMPT REQUIRED)

add_library(Haruka SHARED
    Advanced/HrAudioScene.cpp
    Advanced/HrkHrtfRenderer.cpp
    Advanced/HrkAcousticDsp.cpp
    Advanced/HrkDoppler.cpp
    Advanced/HrkSpatialRenderer.cpp
    Core/HrkAmbisonicPanner.cpp
    Core/HrkAudioError.cpp
    Core/HrkMatrixPanner.cpp
    Core/HrkMixer.cpp
    Core/HrkProxyPlayable.cpp
    Core/HrkResampler.cpp
    Core/HrkSoundPlayer.cpp
    IO/HrAudioBudget.cpp
    IO/HrHrtfDataset.cpp
    IO/HrkWaveMetadata.cpp
    FX/HrkBiquadFilter.cpp
    FX/HrkChorus.cpp
    FX/HrkCompressor.cpp
    FX/HrkDistortion.cpp
    FX/HrkEqualizer.cpp
    FX/HrkFlanger.cpp
    FX/HrkModulatedDelay.cpp
    FX/HrkRingModulator.cpp
    FX/HrkConvolver.cpp
    FX/HrkEcho.cpp
    FX/HrkEffectSlot.cpp
    FX/HrkImpulseGenerator.cpp
    FX/HrkReverb.cpp
    IO/HrkModuleStreamer.cpp
    IO/HrkPlaybackState.cpp
    IO/HrkPlaybackStatePlayable.cpp
    IO/HrkPortAudioDevice.cpp
    IO/HrkRingBufferedStreamer.cpp
    IO/HrkSoundBuffer.cpp
    IO/HrkSoundSource.cpp
    IO/HrkSoundStreamer.cpp
)
add_library(MhLib::Haruka ALIAS Haruka)
mh_configure_shared_lib(Haruka MH_HARUKA_EXPORT)

target_link_libraries(Haruka
    PUBLIC  MhLib::Euphemy MhLib::Elvavena
    PRIVATE SndFile::sndfile SampleRate::samplerate OpenMPT::OpenMPT
)

if(PkgConfig_FOUND)
    pkg_check_modules(PORTAUDIO QUIET IMPORTED_TARGET portaudio-2.0)
    if(PORTAUDIO_FOUND)
        target_link_libraries(Haruka PRIVATE PkgConfig::PORTAUDIO)
        target_compile_definitions(Haruka PRIVATE MH_HAS_PORTAUDIO)
    endif()
endif()

mh_install_library(Haruka)
mh_install_headers("${CMAKE_CURRENT_SOURCE_DIR}" Haruka)
