find_package(OpenMP QUIET)
find_package(OpenSSL REQUIRED)
find_package(ZLIB REQUIRED)
find_package(PNG REQUIRED)
find_package(GIF REQUIRED)
find_package(TurboJPEG REQUIRED)
find_package(SndFile REQUIRED)
find_package(SampleRate REQUIRED)
find_package(OpenMPT REQUIRED)
find_package(WebP REQUIRED COMPONENTS webp webpdecoder webpdemux webpmux)
find_package(Zstd REQUIRED)
find_package(Snappy REQUIRED)
find_package(PhysFS REQUIRED)

add_library(Euphemy SHARED
    Asset/EuphAssetRuntime.cpp
    Config/EuphConfiguration.cpp
    Config/EuphConfigurationElement.cpp
    Io/EuphBufferDevice.cpp
    Io/EuphConstBufferDevice.cpp
    Io/EuphCryptoProxyDevice.cpp
    Io/EuphFile.cpp
    Io/EuphMemoryDevice.cpp
    Io/EuphMemoryMapped.cpp
    Io/EuphNullDevice.cpp
    Io/EuphPlatformDependentFileBase.cpp
    Io/EuphPmrMemoryDevice.cpp
    Io/EuphRandomDevice.cpp
    Io/EuphSaveStorage.cpp
    Io/EuphSocket.cpp
    Io/EuphSnappy.cpp
    Io/EuphStdfileWrapper.cpp
    Io/EuphTempFile.cpp
    Io/EuphTlsDevice.cpp
    Io/EuphZlib.cpp
    Io/EuphPackageArchive.cpp
    Io/EuphPackageArchivePhysFs.cpp
    Io/EuphPackageVariant.cpp
    Io/EuphZstd.cpp
    Io/PhysFS.cpp
    Localization/EuphLocalization.cpp
    Media/Audio/EuphConvolver.cpp
    Media/Audio/EuphModuleRenderer.cpp
    Media/Audio/EuphResampler.cpp
    Media/Audio/EuphSoundFile.cpp
    Media/Audio/EuphSoundClip.cpp
    Media/Audio/EuphWaveMetadata.cpp
    Media/Audio/FFTConvolver/AudioFFT.cpp
    Media/Audio/FFTConvolver/FFTConvolver.cpp
    Media/Audio/FFTConvolver/TwoStageFFTConvolver.cpp
    Media/Audio/FFTConvolver/Utilities.cpp
    Media/Image/EuphASTC.cpp
    Media/Image/EuphDDS.cpp
    Media/Image/EuphGIF.cpp
    Media/Image/EuphKTX2.cpp
    Media/Image/EuphPKM.cpp
    Media/Image/EuphImage.cpp
    Media/Image/EuphImageDecodeTarget.cpp
    Media/Image/EuphImageConvert.cpp
    Media/Image/EuphClut.cpp
    Media/Image/EuphJPEG.cpp
    Media/Image/EuphPNG.cpp
    Media/Image/EuphStandardColour.cpp
    Media/Image/EuphTGA.cpp
    Media/Image/EuphWEBP.cpp
    Media/Video/EuphWebmStream.cpp
    Memory/EuphMemory.cpp
    Memory/EuphVirtualMemory.cpp
    Net/EuphHttpClient.cpp
    Net/EuphHttpCodecs.cpp
    Net/EuphHttpConnection.cpp
    Net/EuphHttpServer.cpp
    Net/EuphNetSecurity.cpp
    Net/EuphStunNatTraversal.cpp
    Platform/EuphEpollPoller.cpp
    Platform/EuphSelectPoller.cpp
    Platform/EuphEventLoopWakeup.cpp
    Platform/EuphEventPollerFactory.cpp
    Platform/EuphFileWatcher.cpp
    Platform/EuphIocp.cpp
    Platform/EuphIoUring.cpp
    Platform/EuphKqueuePoller.cpp
    Platform/EuphWSAPollPoller.cpp
    Util/EuphNeuronProgram.cpp
    Util/EuphNoise.cpp
)
add_library(MhLib::Euphemy ALIAS Euphemy)
mh_configure_shared_lib(Euphemy MH_EUPH_EXPORT)

target_link_libraries(Euphemy
    PUBLIC
        MhLib::Elvavena
    PRIVATE
        ${CMAKE_DL_LIBS}
        PNG::PNG
        GIF::GIF
        TurboJPEG::TurboJPEG
        SndFile::sndfile
        SampleRate::samplerate
        OpenMPT::OpenMPT
        WebP::webp
        WebP::webpdecoder
        WebP::webpdemux
        WebP::webpmux
        Zstd::Zstd
        Snappy::snappy
        PhysFS::PhysFS
        OpenSSL::SSL
        OpenSSL::Crypto
        ZLIB::ZLIB
)

if(WIN32)
    target_link_libraries(Euphemy PRIVATE ws2_32 bcrypt)
endif()

if(OpenMP_CXX_FOUND)
    target_link_libraries(Euphemy PRIVATE OpenMP::OpenMP_CXX)
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR (CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND NOT APPLE))
    target_compile_options(Euphemy PRIVATE -fopenmp)
    target_link_options(Euphemy PRIVATE -fopenmp)
endif()

if(PkgConfig_FOUND)
    pkg_check_modules(LIBURING QUIET IMPORTED_TARGET liburing)
    if(LIBURING_FOUND)
        target_link_libraries(Euphemy PRIVATE PkgConfig::LIBURING)
        target_compile_definitions(Euphemy PRIVATE MH_HAS_IO_URING)
    endif()

    pkg_check_modules(WEBM_CODECS QUIET IMPORTED_TARGET vpx opus)
    if(WEBM_CODECS_FOUND)
        target_link_libraries(Euphemy PRIVATE PkgConfig::WEBM_CODECS)
        target_compile_definitions(Euphemy PUBLIC MH_EUPH_HAS_WEBM_CODECS)
    endif()
endif()

mh_install_library(Euphemy)
mh_install_headers("${CMAKE_CURRENT_SOURCE_DIR}" Euphemy)
