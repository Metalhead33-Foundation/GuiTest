# Kaldi is a header-only HAL contract and recording facade; backends are loaded via dlopen.
add_library(Kaldi INTERFACE)
add_library(MhLib::Kaldi ALIAS Kaldi)
target_include_directories(Kaldi INTERFACE
    "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/Lib>"
    "$<INSTALL_INTERFACE:${MHLIB_INSTALL_INCLUDEDIR}>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)

mh_install_library(Kaldi)
mh_install_headers("${CMAKE_CURRENT_SOURCE_DIR}" Kaldi)
