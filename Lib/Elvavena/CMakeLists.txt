add_library(Elvavena SHARED
    Io/ElvDataSerializationSchema.cpp
    Io/ElvIoDeviceProxy.cpp
    Io/ElvVersionedArchive.cpp
    Io/ElvPackageManifest.cpp
    Io/ElvPackageLinker.cpp
    Net/ElvNetReplicationSchema.cpp
    Net/ElvNetReplicationPolicy.cpp
    Util/Runtime/ElvCrashReport.cpp
    Util/Runtime/ElvLogging.cpp
    Util/Runtime/ElvLaunchOptions.cpp
    Util/Runtime/ElvProfiler.cpp
    Util/Runtime/ElvSettings.cpp
    Input/ElvInputMapping.cpp
    Net/ElvNetSession.cpp
    Net/ElvHttp.cpp
    Util/Core/ElvDynamicLib.cpp
    Util/Concurrency/ElvEventLoop.cpp
    Util/Math/ElvFrustum.cpp
    Util/Concurrency/ElvJobGraph.cpp
    Util/Concurrency/ElvPollingEventLoop.cpp
    Util/Core/ElvRng.cpp
    Util/Concurrency/ElvThreadPool.cpp
    Util/Serialization/ElvUuid.cpp
    Util/Serialization/r128.c
)
add_library(MhLib::Elvavena ALIAS Elvavena)
mh_configure_shared_lib(Elvavena MH_UTIL_EXPORT)

find_path(MHLIB_GLM_INCLUDE_DIR
    NAMES glm/glm.hpp
    HINTS /opt/homebrew/include /usr/local/include
    REQUIRED
)

target_include_directories(Elvavena PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/Lib>"
    "$<BUILD_INTERFACE:${MHLIB_GLM_INCLUDE_DIR}>"
    "$<INSTALL_INTERFACE:${MHLIB_INSTALL_INCLUDEDIR}>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)
target_link_libraries(Elvavena
    PUBLIC Threads::Threads
    PRIVATE ${CMAKE_DL_LIBS}
)
if(CMAKE_SYSTEM_NAME STREQUAL "FreeBSD")
    find_library(EXECINFO_LIBRARY execinfo)
    if(EXECINFO_LIBRARY)
        target_link_libraries(Elvavena PRIVATE "${EXECINFO_LIBRARY}")
    endif()
endif()

mh_install_library(Elvavena)
mh_install_headers("${CMAKE_CURRENT_SOURCE_DIR}" Elvavena)
