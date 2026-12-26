# Kaldi is a header-only HAL contract and recording facade; backends are loaded via dlopen.
add_library(Kaldi INTERFACE)
add_library(MhLib::Kaldi ALIAS Kaldi)
target_include_directories(Kaldi INTERFACE "${CMAKE_SOURCE_DIR}/Lib")
